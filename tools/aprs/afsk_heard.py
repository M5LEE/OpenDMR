"""The APRS receiver prototype's decoded frames (#366, services/aprs_radio.c aprs_radio_heard) read from the radio,
optionally after the other radio sent a test frame ('aprs beacon FREQ frame').

  python tools/aprs/afsk_heard.py [--rx COM22] [--send COM23] [--freq 43350000] [--count 1]
  (the receiving radio running the APRS receiver: --start puts it on VFO A, FM, FREQ with 'aprs rx on')
"""
import argparse
import os
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, '..', '..')
sys.path.insert(0, os.path.join(ROOT, 'tools', 'debug'))
sys.path.insert(0, HERE)
from dm32dbg import Radio, Symbols  # noqa: E402
import afsk_demod  # noqa: E402

HEARD = 4           # aprs_radio.h APRS_RADIO_HEARD
FRAME_MAX = 332     # aprs_demod.h APRS_DEMOD_FRAME_MAX


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rx', default='COM22')
    ap.add_argument('--send', help='the radio that sends test frames (else only read)')
    ap.add_argument('--freq', type=int, default=43350000, help='10 Hz units')
    ap.add_argument('--count', type=int, default=1, help='test frames to send')
    ap.add_argument('--start', action='store_true', help="'aprs rx on' and VFO A FM on FREQ first")
    a = ap.parse_args()
    sym = Symbols(os.path.join(ROOT, 'src', 'build', 'opendmr.elf'))
    rx = Radio(a.rx)
    stats = sym.resolve('aprs_radio_stats')
    if a.start:
        rx.cli('aprs rx on')
        rx.cli('set vfo=A rx=%d tx=%d mode=FM' % (a.freq, a.freq))
        time.sleep(0.5)
    rx.value_write(stats + 8, 4, 0)  # busy_max_us from now on
    n0 = rx.value_read(sym.resolve('aprs_radio_heard_n'), 4)
    if a.send:
        tx = Radio(a.send)
        for _ in range(a.count):
            tx.cli('aprs beacon %d frame' % a.freq, retries=1)  # once: a resend would send it again
            time.sleep(2.5)
    n = rx.value_read(sym.resolve('aprs_radio_heard_n'), 4)
    halves, missed, busy, crc_errors = struct.unpack('<4I', rx.mem_read(stats, 16))
    lengths = struct.unpack('<%dH' % HEARD, rx.mem_read(sym.resolve('aprs_radio_heard_len'), 2 * HEARD))
    base = sym.resolve('aprs_radio_heard')
    for k in range(max(n0, n - HEARD), n):
        i = k % HEARD
        print(afsk_demod.ax25_text(rx.mem_read(base + i * FRAME_MAX, lengths[i])))
    print('frames %d new (%d in all); halves %d, missed %d, busiest half %d us, crc errors %d' %
          (n - n0, n, halves, missed, busy, crc_errors))


if __name__ == '__main__':
    main()
