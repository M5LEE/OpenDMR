"""One test frame from the sending radio, then the receiving radio's banner (ui.c) read back (#366): the station goes
into the last heard list (aprs_heard.c). The address from the ELF by nm (a static).

  python tools/aprs/aprs_banner_check.py [--rx COM22] [--send COM23] [--freq 43350000]
"""
import argparse
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, '..', '..')
sys.path.insert(0, os.path.join(ROOT, 'tools', 'debug'))
from dm32dbg import Radio  # noqa: E402

ELF = os.path.join(ROOT, 'src', 'build', 'opendmr.elf')
NM = os.path.join(ROOT, 'toolchain', 'MinGW', 'csky-elfabiv2-tools', 'bin', 'csky-elfabiv2-nm')


def statics():
    """name -> (address, size) of the b/d symbol banner"""
    out = {}
    for line in subprocess.run([NM, '-S', ELF], capture_output=True, text=True, check=True).stdout.splitlines():
        p = line.split()
        if len(p) == 4 and p[2] in 'bBdD' and p[3] == 'banner':
            out[p[3]] = (int(p[0], 16), int(p[1], 16))
    return out


def text(b):
    return b.split(b'\0')[0].decode('utf-8', 'replace')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rx', default='COM22')
    ap.add_argument('--send', default='COM23')
    ap.add_argument('--freq', type=int, default=43350000)
    a = ap.parse_args()
    s = statics()
    rx = Radio(a.rx)
    Radio(a.send).cli('aprs beacon %d frame' % a.freq, retries=1)  # once: a resend would send it again
    time.sleep(1.6)
    b = rx.mem_read(s['banner'][0], s['banner'][1])
    print('banner: showing %d, title %r, right %r, line %r' % (b[0], text(b[8:56]), text(b[56:104]), text(b[104:152])))


if __name__ == '__main__':
    main()
