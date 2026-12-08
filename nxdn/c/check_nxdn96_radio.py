"""Build the handset NXDN RX and TX interlock test on a PC; never touches a radio."""
import argparse
import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent


def extract(service, real_poll=False):
    s = (service / 'nxdn_radio.c').read_text(encoding='utf-8')
    afrx = (service / 'afrx.c').read_text(encoding='utf-8')
    phy = (service / 'p25_phy.c').read_text(encoding='utf-8')

    def part(first, last):
        a = s.index(first)
        return s[a:s.index(last, a + len(first))]

    wide = 'void nxdn_radio_start(bool' in s or 'bool nxdn_radio_start(bool' in s
    bound = 'nxdn_radio_start(bool rate9600, uint8_t' in s
    superframe = 'static bool in_superframe96;' in s
    tx96 = 'static const afrx_ops_t ops96_tx;' in s
    first = afrx.index('        int n;\n        bool half_end;')
    last = afrx.index('        if (running && o->poll)', first)
    capture = 'static void capture_pass(const afrx_ops_t *o)\n{\n' + afrx[first:last] + '}\n'
    gather = ['#define BENCH_HAVE_NX96\nstatic bool receive96;' if wide else '',
              'static bool in_superframe96;' if superframe else '',
              ('#define BENCH_BOUND_RX\nstatic uint8_t rx_ran96;\nstatic uint16_t rx_id96;\n'
               'static const voice_play_cfg_t play_cfg96;\nvoid voice_play_cut(void) {}') if bound else '',
              part('static void call_begin(void)', '/* ---- the voice ---- */'),
              part('static void sync_gap96(' if bound else ('static bool message96(' if wide else
                   'static void on_frame(void *ctx'), '/* ---- the playback'),
              ('#define BENCH_HAVE_NX96_TX\n' + part('#define TX96_DEV_SCALE', '#define TX96_MIC_WAIT_MS') +
               phy[phy.index('bool p25_phy_active(void)'):phy.index('static void restore(void)')] +
               'static uint16_t tx_dst, tx96_dst;\nstatic bool tx_individual, tx96_individual, tx96_armed;\n'
               'static bool tx96_pending;\nstatic uint32_t tx96_frequency, tx96_press, tx96_mod_scale;\n'
               'static const afrx_ops_t ops96_tx;\n' if tx96 else ''),
              part('void nxdn_radio_set_target(' if tx96 else 'void nxdn_radio_transmit(bool on)',
                   '/* ---- receiving'),
              part('static void rx_init(', 'static void samples('),
              part('static void poll(void)' if real_poll else 'static void end_call(void)',
                   'bool nxdn_radio_call('), capture]
    if real_poll:
        timeout = re.search(r'^#define CALL_TIMEOUT\s+[0-9]+', s, re.M)
        if timeout is None:
            raise ValueError('CALL_TIMEOUT missing from the handset source.')
        gather.insert(0, timeout.group())
    return '\n'.join(gather)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('--cc', default='gcc')
    p.add_argument('--zig', action='store_true')
    p.add_argument('--real-poll', action='store_true', help='exercise the production silence timeout')
    replay = p.add_mutually_exclusive_group()
    replay.add_argument('--capture96', type=Path, help='8 kHz signed little-endian PCM from a clear NXDN96 EHR capture')
    replay.add_argument('--continuity96', type=Path, help='private short tap ending in a repeated FACCH1 with bad SACCH')
    a = p.parse_args()
    service = a.source.resolve() / 'src' / 'services'
    cmd = [a.cc, 'cc'] if a.zig else [a.cc]
    if a.zig and os.name == 'nt':
        cmd += ['-target', 'x86_64-windows-gnu']
    with TemporaryDirectory(dir=HERE, prefix='nx96-host-') as tmp:
        d = Path(tmp)
        (d / 'nxdn96_radio_test.inc').write_text(extract(service, a.real_poll), encoding='utf-8')
        out = d / ('test_nxdn96_radio.exe' if os.name == 'nt' else 'test_nxdn96_radio')
        if a.real_poll:
            cmd.append('-DBENCH_REAL_POLL')
        r = subprocess.run(cmd + ['-O2', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-I', str(d), '-I', str(service),
                                  str(HERE / 'test_nxdn96_radio.c'), str(service / 'nxdn_core.c'),
                                  str(service / 'fsk4.c'), '-lm', '-o', str(out)])
        if r.returncode != 0:
            return 2
        args = (['--continuity96', str(a.continuity96.resolve())] if a.continuity96 else
                [str(a.capture96.resolve())] if a.capture96 else [])
        return subprocess.run([str(out), *args], cwd=d).returncode


if __name__ == '__main__':
    raise SystemExit(main())
