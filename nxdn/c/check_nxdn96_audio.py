"""Compile and exercise host NXDN96 playback and payload regressions; no real I/O."""
import argparse
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent


def playback(s):
    # The task body executes one loop after each fake tick; the code for all queue operations and feeder decisions
    # is the exact C from voice_play.c. The harness replaces the RTOS, analog controls and hardware FIFO only.
    declarations = s[s.index('#define PATH_SETTLE_MS'):s.index('// the audio switch')]
    declarations = '\n'.join(x for x in declarations.splitlines() if not x.startswith(('static StaticTask_t',
                              'static StackType_t', 'static TaskHandle_t')))
    helpers = s[s.index('static void path('):s.index('static void feed_task(')]
    prefix = '        vTaskDelay(1);\n'
    start = s.index(prefix, s.index('static void feed_task(')) + len(prefix)
    body = s[start:s.index('\n    }\n}', start)]
    rt = 'static bool feeder = true;\nstatic void task_start(void) {}\n'
    loop = 'static void vTaskDelay(TickType_t delta) {\n    ticks += delta;\n' + body + '\n}\n'
    api = s[s.index('void voice_play_start('):s.index('/* ---- the beeps')]
    flag = '#define HAVE_NX96_TAIL\n' if 'void voice_play_cut(' in s else ''
    return flag + declarations + '\n' + helpers + rt + loop + api


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('source', type=Path, help='source tree to test against')
    ap.add_argument('--cc', required=True, help='Zig Windows host compiler path')
    a = ap.parse_args()
    service = a.source.resolve() / 'src' / 'services'
    with TemporaryDirectory(dir=HERE, prefix='nx96-audio-') as tmp:
        build = Path(tmp)
        (build / 'nxdn96_play_test.inc').write_text(playback((service / 'voice_play.c').read_text(encoding='utf-8')),
                                                  encoding='utf-8')
        failures = 0
        for name in ('play', 'halves'):
            out = build / f'{name}.exe'
            cmd = [a.cc, 'cc', '-target', 'x86_64-windows-gnu', '-O2', '-Wall', '-Wextra', '-Werror',
                   '-I', str(build), '-I', str(service), str(HERE / f'test_nxdn96_{name}.c')]
            if name == 'halves':
                cmd += [str(service / 'fsk4.c'), '-lm']
            subprocess.run([*cmd, '-o', str(out)], check=True)
            rc = subprocess.run([str(out)], cwd=build).returncode
            failures += rc != 0
        return int(failures != 0)


if __name__ == '__main__':
    raise SystemExit(main())
