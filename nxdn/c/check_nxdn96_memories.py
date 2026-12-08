"""Run the real codeplug codec and Channel Details NXDN96 branches on a host fixture."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory
import zlib

HERE = Path(__file__).resolve().parent
OFFICIAL_ZIP_SHA = 'c2e908413d00a81b91d15f38fb17a9f63e24e5525d9663d4dc66ce7b623b93b5'


def span(src, start, end):
    i = src.index(start)
    return src[i:src.index(end, i + len(start))]


def extract(src):
    cp = (src / 'services' / 'codeplug.c').read_text(encoding='utf-8')
    details = (src / 'app' / 'channel_details.c').read_text(encoding='utf-8')
    cs = (src / 'app' / 'channel_screen.c').read_text(encoding='utf-8')
    scan_src = (src / 'app' / 'scan.c').read_text(encoding='utf-8')
    gate_name = 'bool codeplug_cps_channel_sector_allowed('
    gate_stub = '' if gate_name in cp else (
        'bool codeplug_cps_channel_sector_allowed(uint32_t a, const uint8_t *p) { (void)a; (void)p; return true; }')
    body = span(details, 'static void change(int item,', 'static const char *on_off')
    cases = [span(body, '        case ITEM_BANDWIDTH:', '        case ITEM_STEP:'),
             span(body, '        case ITEM_RX_ONLY:', '        case ITEM_P25_TRUNK:')]
    helpers = ''
    if 'static void set_nxdn96_rx_only(' in details:
        helpers = span(details, 'static void set_nxdn96_rx_only(', '// LEFT (-1) / RIGHT (+1) on an item')
    return '\n'.join((
        span(cp, 'uint32_t codeplug_bcd_to_int(', 'static uint32_t swap32('),
        span(cp, 'static uint32_t int_to_bcd(', '// codeplugSetUserDMRID'),
        span(cp, 'static uint16_t css_from_codeplug(', 'static uint32_t channel_address(int number)\n{'),
        span(cp, '// The 56 stored bytes to numbers', '// At power off: the last used table'),
        gate_stub,
        span(cp, 'static const struct {\n    uint32_t min;', '// The bit of the channel in the table'),
        span(cp, 'bool codeplug_read_vfo(', '// The power byte of every channel'),
        helpers,
        'static void change_details(bool bandwidth, bool on) {\n    bool fm = edit->mode != CODEPLUG_MODE_DMR;\n'
        '    enum { ITEM_BANDWIDTH, ITEM_RX_ONLY };\n    switch (bandwidth ? ITEM_BANDWIDTH : ITEM_RX_ONLY) {\n'
        + ''.join(cases) + '    }\n}',
        span(cs, 'static void compute_radio_channel(void)\n{', '// The channel of the screen'),
        span(scan_src, 'void scan_stop(scan_t *scan)', 'static int8_t on_boot'),
        span(scan_src, 'scan_key_t scan_key(scan_t *scan,', 'scan_key_t scan_rotary('),
        'static void home_bandwidth(void) {\n    bool dmr = channel.mode == CODEPLUG_MODE_DMR;\n'
        '    enum { KEYMAP_TS_OR_BANDWIDTH };\n    switch (KEYMAP_TS_OR_BANDWIDTH) {\n'
        + span(cs, '        case KEYMAP_TS_OR_BANDWIDTH:', '        case KEYMAP_TS_CLEAR:') + '    }\n}',
        'static bool home_ptt(const ui_event_t *ev) {\n'
        + span(cs, '    keymap_action_t action;', '    action = keymap_action(ev, KEYMAP_SCREEN_CHANNEL);')
        + '    (void)action;\n'
        + span(cs, '            if ((ev->key == UI_KEY_PTT) && (ev->type == UI_EVENT_KEY_PRESS)) {',
               '            if (((ev->key == UI_KEY_UP)') + '    return false;\n}',
    ))


def check_shipped_cps(archive, exe, work):
    """Exercise the exact released CPS codec on one synthetic record; no browser, hardware or user data."""
    from zipfile import ZipFile
    if hashlib.sha256(archive.read_bytes()).hexdigest() != OFFICIAL_ZIP_SHA:
        raise ValueError('Unexpected OpenDMR v0.12.2 archive')
    with ZipFile(archive) as package:
        page = package.read('OpenDMR-0.12.2/opendmr-cps.html').decode()
    packed = re.search(r'const A=("[^"\\]+"),s=("[^"\\]+")', page)
    length = re.search(r'b\.subarray\(0,(\d+)\)', page)
    if packed is None or length is None:
        raise ValueError('Unexpected bundled CPS format')
    alphabet, code = map(json.loads, packed.groups())
    values = {key: i for i, key in enumerate(alphabet)}
    data = bytearray()
    for offset in range(0, len(code), 5):
        value = 0
        for key in code[offset:offset + 5]:
            value = value * 85 + values[key]
        data.extend(value.to_bytes(4, 'big'))
    _, script = zlib.decompress(data[:int(length.group(1))], -15).decode().split('\0', 1)
    head = script[:script.index('const __lang_en=')]
    values = subprocess.check_output([str(exe), 'export-wide', 'noncanonical-ran'], cwd=work, text=True).strip()
    fixture = work / 'cps-check.cjs'
    fixture.write_text(head + '''
const assert = require('node:assert/strict');
const C = __codeplug_codeplug.Codeplug;
const at = __codeplug_layout.channelAddress(1);
const original = Buffer.from(process.argv[2], 'hex');
assert.equal(original.length, 56);
const image = C.blankImage();
const view = Object.create(C.prototype);
view.img = image;
for (const change of ['none', 'name', 'retune', 'ran', 'clear-rx-only', 'mode']) {
    image.set(original, at);
    const ch = view.readChannel(1);
    assert.equal(ch.mode, 'NXDN');
    assert.equal(ch.rxOnly, true); // legacy record cannot transmit if not edited
    if (change === 'name') ch.name = 'RENAMED';
    if (change === 'retune') { ch.rx += 12500; ch.tx += 12500; }
    if (change === 'ran') ch.ran = (ch.ran + 1) % 64;
    if (change === 'clear-rx-only') ch.rxOnly = false;
    if (change === 'mode') ch.mode = 'FM';
    view.writeChannel(ch);
    console.log(change, Buffer.from(image.slice(at, at + 56)).toString('hex'));
}
''', encoding='utf8')
    result = subprocess.check_output(['node', str(fixture), values], cwd=work, text=True, timeout=12).splitlines()
    assert [x.split()[0] for x in result] == ['none', 'name', 'retune', 'ran', 'clear-rx-only', 'mode']
    for row in result:
        change, raw = row.split()
        benign = change in ('none', 'name')
        if change != 'mode':
            subprocess.run([str(exe), 'import-wide', raw, 'tx' if benign else 'rx'], cwd=work, check=True, timeout=5)
        subprocess.run([str(exe), 'cps-edit', values, raw, 'allow' if benign else 'refuse'], cwd=work, check=True, timeout=5)
    # A stale CPS snapshot must not put a retired TX permission back into the slot.
    subprocess.run([str(exe), 'cps-reactivate', values], cwd=work, check=True, timeout=5)
    print('CPS v0.14.3: no-op/rename preserves wide TX; retune, RAN, mode, deletion and stale opt-in writes are refused.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('--cc', default='gcc')
    parser.add_argument('--zig', action='store_true')
    parser.add_argument('--official-archive', type=Path, help='optional exact v0.12.2 archive for the offline CPS test')
    parser.add_argument('--export-record', type=Path, help='save a synthetic production-codec fixture for offline rollback checks')
    args = parser.parse_args()
    src = args.source.resolve() / 'src'
    cc = [args.cc, 'cc'] if args.zig else [args.cc]
    if args.zig and os.name == 'nt':
        cc.extend(['-target', 'x86_64-windows-gnu'])
    with TemporaryDirectory(dir=HERE, prefix='nx96-memories-') as temp:
        work = Path(temp)
        (work / 'nxdn96_memories.inc').write_text(extract(src), encoding='utf-8')
        exe = work / ('test.exe' if os.name == 'nt' else 'test')
        subprocess.run([*cc, '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-I', str(work),
                        '-I', str(src / 'services'), str(HERE / 'test_nxdn96_memories.c'),
                        str(src / 'services' / 'crc.c'), '-o', str(exe)], check=True)
        status = subprocess.run([str(exe)], cwd=work, timeout=5).returncode
        if status == 0 and args.official_archive is not None:
            check_shipped_cps(args.official_archive.resolve(), exe, work)
        if status == 0 and args.export_record is not None:
            record = bytes.fromhex(subprocess.check_output([str(exe), 'export-wide'], cwd=work, text=True, timeout=5))
            assert len(record) == 56
            with args.export_record.open('xb') as f:
                f.write(record)
        return status


if __name__ == '__main__':
    raise SystemExit(main())
