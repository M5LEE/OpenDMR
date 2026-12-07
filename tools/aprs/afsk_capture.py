"""An APRS frame sent by one radio, recorded by the other's APRS receiver prototype (#366, services/aprs_radio.c)
and decoded here (afsk_demod.py).

The receiving radio: 'aprs rx on' runs the APRS receiver on its FM channel; its
samples() copies the 8 kHz discriminator recording into aprs_radio_tap (2.5 s) once armed. The sending radio:
the cable command 'aprs beacon FREQ frame' sends one test frame (services/aprs.c aprs_test_frame).

  python tools/aprs/afsk_capture.py name [--rx COM22] [--tx COM23] [--freq 43350000]
  (both radios run this build; the receiving one is put on VFO A, FM, FREQ, 'aprs rx on'; restore it afterwards)
"""
import argparse
import os
import sys
import time

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, '..', '..')
sys.path.insert(0, os.path.join(ROOT, 'tools', 'debug'))
sys.path.insert(0, HERE)
from dm32dbg import Radio, Symbols  # noqa: E402
import afsk_demod  # noqa: E402

TAP = 20000  # aprs_radio.h APRS_RADIO_TAP


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('name')
    ap.add_argument('--rx', default='COM22')
    ap.add_argument('--tx', default='COM23')
    ap.add_argument('--freq', type=int, default=43350000, help='10 Hz units')
    a = ap.parse_args()
    sym = Symbols(os.path.join(ROOT, 'src', 'build', 'opendmr.elf'))
    rx = Radio(a.rx)
    tx = Radio(a.tx)
    arm, count = (sym.resolve(n) for n in ('aprs_radio_tap_arm', 'aprs_radio_tap_n'))
    halves = sym.resolve('aprs_radio_stats')

    rx.cli('aprs rx on')
    rx.cli('set vfo=A rx=%d tx=%d mode=FM' % (a.freq, a.freq))
    time.sleep(0.5)
    h0 = rx.value_read(halves, 4)
    time.sleep(0.3)
    if rx.value_read(halves, 4) == h0:
        raise SystemExit('the APRS receiver is not running on %s (no halves)' % a.rx)
    rx.value_write(arm, 4, 1)
    tx.cli('aprs beacon %d frame' % a.freq, retries=1)  # once: a resend would send it again
    end = time.time() + 6
    while rx.value_read(arm, 4) != 0 and time.time() < end:
        time.sleep(0.2)
    n = rx.value_read(count, 4)
    raw = rx.mem_read(sym.resolve('aprs_radio_tap'), n * 2)
    x = np.frombuffer(raw, '<i2').astype(float)
    out = os.path.join(HERE, 'data')
    os.makedirs(out, exist_ok=True)
    np.save(os.path.join(out, a.name + '.npy'), x)
    print('%d samples (%.2f s): mean %.0f, std %.0f, min %.0f, max %.0f' %
          (len(x), len(x) / 8000, x.mean(), x.std(), x.min(), x.max()))
    frames = afsk_demod.demodulate(x)
    for f in frames:
        print(afsk_demod.ax25_text(f))
    print('%d frame(s)' % len(frames))


if __name__ == '__main__':
    main()
