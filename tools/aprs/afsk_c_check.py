"""The firmware's demodulator (src/services/aprs_demod.c, built for the PC from tools/aprs/c) against the Python
model: the self test's synthetic frames and the recordings in tools/aprs/data.

  python tools/aprs/afsk_c_check.py [--gcc C:/msys64/ucrt64/bin/gcc.exe]
"""
import argparse
import glob
import os
import subprocess
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, '..', '..')
sys.path.insert(0, HERE)
import afsk_demod  # noqa: E402


def build(gcc, out):
    src = os.path.join(ROOT, 'src', 'services')
    env = dict(os.environ, PATH=os.path.dirname(gcc) + os.pathsep + os.environ['PATH'])
    subprocess.check_call([gcc, '-O2', '-Wall', '-Wextra', '-I', src, '-o', out,
                           os.path.join(HERE, 'c', 'aprs_demod_pc.c'), os.path.join(src, 'aprs_demod.c')], env=env)


def run(exe, x):
    x = np.clip(np.asarray(x), -32768, 32767).astype('<i2')
    raw = exe + '.raw'  # a file: stdin is text mode on Windows
    with open(raw, 'wb') as f:
        f.write(x.tobytes())
    r = subprocess.run([exe, raw], capture_output=True, check=True)
    return [bytes.fromhex(l) for l in r.stdout.decode().split()], r.stderr.decode().strip()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gcc', default='C:/msys64/ucrt64/bin/gcc.exe')
    a = ap.parse_args()
    exe = os.path.join(tempfile.gettempdir(), 'aprs_demod_pc.exe')
    build(a.gcc, exe)
    rng = np.random.default_rng(1)
    info = '!4339.19N/07923.03W>OpenDMR RX test'
    ok = total = 0
    for tilt in (-6, 0, 6):
        for snr in (20, 12, 8):
            sig = afsk_demod.afsk(afsk_demod.frame_bits(info), tilt)
            sig = np.concatenate([np.zeros(800), sig, np.zeros(800)])
            noise = rng.normal(0, np.sqrt(np.mean(sig ** 2)) / 10 ** (snr / 20), len(sig))
            frames, log = run(exe, (sig + noise + 0.3) * 8000)
            good = len(frames) == 1 and afsk_demod.ax25_text(frames[0]).endswith(info)
            ok += good
            total += 1
            print('tilt %+d dB, SNR %2d dB: %s (%s)' % (tilt, snr, 'ok' if good else 'FAILED', log))
    for path in sorted(glob.glob(os.path.join(HERE, 'data', '*.npy'))):
        x = np.load(path)
        frames, log = run(exe, x)
        model = afsk_demod.demodulate(x)
        good = frames == model
        ok += good
        total += 1
        print('%s: %s, %s (%s)' % (os.path.basename(path), [afsk_demod.ax25_text(f) for f in frames],
                                   'as the model' if good else 'NOT as the model %d' % len(model), log))
    print('%d / %d' % (ok, total))
    sys.exit(0 if ok == total else 1)


if __name__ == '__main__':
    main()
