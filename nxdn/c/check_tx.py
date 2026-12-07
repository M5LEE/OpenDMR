"""nxdn_core.c's transmit side (nxdn/c/test_tx.c) against nxdn/py/tx.py: the same call, symbol by symbol, and the
preamble and FSW against TS 1-A. Built with the PC's gcc (GCC=... for another one), nothing written in the tree.

  python nxdn/c/check_tx.py [frames.bit] [--src 4601] [--dst 46025] [--ran 1]

Without a file: two calls, pseudo-random frames (37, a partial last group of 4) with edge-of-range IDs, and 60 frames
of the 1031 Hz test vector. Exit: 0 identical, 1 different, 2 not built or not run.
"""
import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, '..', '..')
SERVICES = os.path.join(ROOT, 'src', 'services')
sys.path.insert(0, os.path.join(ROOT, 'nxdn', 'py'))
import tx  # noqa: E402

LEVEL = np.array([1, 3, -1, -3])  # dibit -> symbol
PREAMBLE = [3, 3, 3, -3, 3, -3, 3, 3, -3, -3, -3, 3]  # TS 1-A Table 4.4-1: 0x5775FD
FSW = [-3, 1, -3, 3, -3, -3, 3, 3, -1, 3]  # TS 1-A Table 4.4-2: 0xCDF59, at the start of every frame
FRAME = 192
FIELDS = ((10, 'FSW'), (18, 'LICH'), (48, 'SACCH'), (FRAME, 'VCH / FACCH1'))
CASES = (('pseudo-random frames', hashlib.shake_256(b'OpenDMR NXDN check_tx').digest(37 * 9), 1, 65535, 63),
         ('1031 Hz test vector', bytes.fromhex('CEA8FE83ACC458200A') * 60, 4601, 46025, 1))


def gcc():
    """GCC from the environment, else gcc on the PATH, else MSYS2's UCRT64 gcc on Windows"""
    if os.environ.get('GCC'):
        return os.environ['GCC']
    msys = 'C:/msys64/ucrt64/bin/gcc.exe'
    return shutil.which('gcc') or (msys if os.name == 'nt' and os.path.exists(msys) else 'gcc')


def build(cc, out_dir):
    exe = os.path.join(out_dir, 'test_tx' + ('.exe' if os.name == 'nt' else ''))
    env = dict(os.environ)
    if os.path.dirname(cc):  # its DLLs and cc1 found by the PATH on Windows
        env['PATH'] = os.path.dirname(cc) + os.pathsep + env.get('PATH', '')
    cmd = [cc, '-O2', '-Wall', '-Wextra', '-I', SERVICES, '-o', exe, os.path.join(HERE, 'test_tx.c'),
           os.path.join(SERVICES, 'nxdn_core.c'), os.path.join(SERVICES, 'fsk4.c'), '-lm']
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, errors='replace', env=env)
    except OSError as e:
        sys.stderr.write('cannot run the C compiler %r: %s (set GCC to a gcc for this computer)\n' % (cc, e))
        sys.exit(2)
    if r.returncode:
        sys.stderr.write(r.stdout + r.stderr + 'test_tx.c did not build with %s\n' % cc)
        sys.exit(2)
    return exe, env


def where(k):
    if k < len(PREAMBLE):
        return 'preamble symbol %d' % k
    f, s = divmod(k - len(PREAMBLE), FRAME)
    return 'frame %d symbol %d (%s)' % (f, s, next(name for end, name in FIELDS if s < end))


def check(exe, env, bits, frames, src, dst, ran):
    """'' when the C call is the Python one and has TS 1-A's preamble and FSWs, else what differs"""
    try:
        r = subprocess.run([exe, bits, str(src), str(dst), str(ran)], capture_output=True, env=env, timeout=60)
    except (OSError, subprocess.TimeoutExpired) as e:
        sys.stderr.write('test_tx did not run: %s\n' % e)
        sys.exit(2)
    c = np.frombuffer(r.stdout, np.uint8)
    if r.returncode or not len(c) or c.max() > 3:
        return 'test_tx failed (exit %d, %d bytes out, not all dibits)' % (r.returncode, len(c))
    c_sym = LEVEL[c]
    py_sym, n = tx.call(frames, src, dst, ran, 2400)
    py_sym = py_sym.astype(int)
    want = len(PREAMBLE) + FRAME * (2 + (len(frames) + 3) // 4)  # first, voice, last frames
    print('  C %d symbols, Python %d, %d expected (%d voice frames in %d frames)'
          % (len(c_sym), len(py_sym), want, len(frames), n))
    if len(c_sym) != want or len(py_sym) != want:
        return 'lengths differ'
    for name, sym in (('C', c_sym), ('Python', py_sym)):
        if sym[:len(PREAMBLE)].tolist() != PREAMBLE:
            return '%s preamble %s, TS 1-A %s' % (name, sym[:len(PREAMBLE)].tolist(), PREAMBLE)
        for at in range(len(PREAMBLE), want, FRAME):
            if sym[at:at + len(FSW)].tolist() != FSW:
                return '%s FSW at %s: %s, TS 1-A %s' % (name, where(at), sym[at:at + len(FSW)].tolist(), FSW)
    diff = np.nonzero(c_sym != py_sym)[0]
    if len(diff):
        k = diff[0]
        return '%d symbols differ, the first at %d, %s: C %+d, Python %+d' % (len(diff), k, where(k), c_sym[k],
                                                                           py_sym[k])
    return ''


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('bits', nargs='?', help='AMBE+2 frames, 9 bytes each (default: the two built-in calls)')
    ap.add_argument('--src', type=int, default=4601)
    ap.add_argument('--dst', type=int, default=46025)
    ap.add_argument('--ran', type=int, default=1)
    a = ap.parse_args()
    if a.bits:
        with open(a.bits, 'rb') as f:
            cases = [(a.bits, f.read(), a.src, a.dst, a.ran)]
    else:
        cases = CASES
    failed = 0
    with tempfile.TemporaryDirectory() as tmp:
        exe, env = build(gcc(), tmp)
        for name, data, src, dst, ran in cases:
            print('%s: %d -> %d, RAN %d' % (name, src, dst, ran))
            bits = os.path.join(tmp, 'frames.bit')
            with open(bits, 'wb') as f:
                f.write(data)
            frames = [data[i:i + 9] for i in range(0, len(data) - 8, 9)]
            if not frames:
                sys.exit('%s: no 9-byte frames' % name)
            err = check(exe, env, bits, frames, src, dst, ran)
            print('  ' + (err or 'identical, preamble and FSWs as TS 1-A'))
            failed += bool(err)
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
