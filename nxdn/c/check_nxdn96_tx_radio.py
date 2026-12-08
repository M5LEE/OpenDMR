"""Execute the radio's NXDN96 send loop and physical FIFO with synthetic time and mic PCM."""
import argparse
import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent


def part(src, start, end):
    at = src.index(start)
    return src[at:src.index(end, at + len(start))]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('--cc', default='gcc')
    p.add_argument('--zig', action='store_true')
    a = p.parse_args()
    services = a.source.resolve() / 'src' / 'services'
    phy = (services / 'p25_phy.c').read_text(encoding='utf-8')
    radio = (services / 'nxdn_radio.c').read_text(encoding='utf-8')
    rf = (services / 'radio_rf.c').read_text(encoding='utf-8')
    keys = (services.parent / 'drivers' / 'keys.c').read_text(encoding='utf-8')
    inp = (services / 'input.c').read_text(encoding='utf-8')
    inputs = (services / 'input.h').read_text(encoding='utf-8')
    key_code = part(keys, '#define PIN_KEY_1', 'static bool column_down(')
    key_code += part(keys, 'bool RAM_CODE keys_nxdn96_ptt_down(', '// The caller holds the LCD bus')
    key_code += part(inp, '#define PTT96_SAMPLE_STALE_MS', 'static uint32_t long_ms(')
    macros = []
    for name in ('TX_FIFO', 'TX_BLOCK_DIBITS', 'TX_RF_SETUP_MS', 'TX_UNDERRUN_STOP'):
        match = re.search(rf'^#define {name}[ \t]+.*$', phy, re.M)
        if match is None:
            raise ValueError(f'Missing FIFO constant {name}')
        macros.append(match.group())
    phy_code = '\n'.join(macros) + '\nstatic uint8_t fifo[TX_FIFO];\n' + part(phy, 'uint32_t p25_phy_tx_level(void)', 'static void RAM_CODE write_half(')
    phy_send = ('static uint32_t saved_tx_work_mode, saved_tx_layer2, saved_tx_txrx;\n'
                'static bool tx96_guarded;\n' + part(phy, 'int p25_phy_tx_begin(bool ', '/* ---- the transmit test'))
    rf_code = part(rf, '#define RF96_SETUP_MS', 'static void rf_task_main(')
    # Exercise the actual RF notification dispatch, with the one blocking wait replaced by a chosen bitmask.
    task = part(rf, 'static void rf_task_main(', 'static void RAM_CODE rf_ask(')
    task = task.replace('static void rf_task_main(void *arg)', 'static void test_rf_dispatch(uint32_t bits)', 1)
    task = task.replace('    (void)arg;\n', '').replace('    for (;;) {', '    do {', 1)
    task = re.sub(r'        xTaskNotifyWait\([^;]+;', '        asked = bits;', task, count=1)
    task = task.rstrip().removesuffix('    }\n}') + '    } while (false);\n}\n'
    start = '/* ---- NXDN96 bench transmit ---- */'
    ref = part(radio, start, 'void nxdn_radio_transmit(')
    cc = [a.cc, 'cc'] if a.zig else [a.cc]
    if a.zig and os.name == 'nt':
        cc += ['-target', 'x86_64-windows-gnu']
    with TemporaryDirectory(dir=HERE, prefix='nx96-txradio-') as tmp:
        d = Path(tmp)
        (d / 'tx96_fifo.inc').write_text(phy_code, encoding='utf-8')
        (d / 'tx96_phy.inc').write_text(phy_send, encoding='utf-8')
        (d / 'tx96_rf.inc').write_text(rf_code, encoding='utf-8')
        (d / 'tx96_input.inc').write_text(key_code, encoding='utf-8')
        (d / 'input.h').write_text(inputs, encoding='utf-8')
        (d / 'tx96_rf_dispatch.inc').write_text(task, encoding='utf-8')
        (d / 'tx96_radio.inc').write_text(ref, encoding='utf-8')
        out = d / ('tx96_radio.exe' if os.name == 'nt' else 'tx96_radio')
        subprocess.run([*cc, '-O2', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-Wno-unused-variable',
                        '-I', str(d), '-I', str(services), '-I', str(services.parent / 'drivers'),
                        str(HERE / 'test_nxdn96_tx_radio.c'),
                        str(services / 'nxdn_core.c'), str(services / 'fsk4.c'), '-o', str(out)], check=True)
        return subprocess.run([str(out)], cwd=d, timeout=15).returncode


if __name__ == '__main__':
    raise SystemExit(main())
