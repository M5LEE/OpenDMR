"""The firmware's APRS parser (src/services/aprs_parse.c, built for the PC from tools/aprs/c) on packets made here
from APRS 1.0.1: uncompressed, compressed, Mic-E (encoded here), status, message, and kinds not kept.

  python tools/aprs/aprs_parse_check.py [--gcc C:/msys64/ucrt64/bin/gcc.exe]
"""
import argparse
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, '..', '..')


def addr(call, last=False):
    name, _, ssid = call.partition('-')
    return bytes([ord(c) << 1 for c in name.ljust(6)]) + bytes([0x60 | (int(ssid or 0) << 1) | (1 if last else 0)])


def frame(src, dst, info, path=()):
    a = addr(dst) + addr(src, not path)
    for i, p in enumerate(path):
        a += addr(p, i == len(path) - 1)
    return a + b'\x03\xF0' + info


def mic_e(lat, lon, rest=b'', symbol=b'/>'):  # table, code
    """Mic-E (APRS 1.0.1 chapter 10): message bits 'En route' (101), the destination and information field"""
    alat, alon = abs(lat), abs(lon)
    d = int(alat)
    hund = round((alat - d) * 6000)
    digits = '%02d%02d%02d' % (d, hund // 100, hund % 100)
    dest = ''
    msg = (1, 0, 1)
    for i, ch in enumerate(digits):
        v = int(ch)
        if i < 3:
            dest += chr(ord('P') + v) if msg[i] else ch
        elif i == 3:
            dest += chr(ord('P') + v) if lat >= 0 else ch
        elif i == 4:
            dest += chr(ord('P') + v) if alon >= 100 or alon < 10 else ch
        else:
            dest += chr(ord('P') + v) if lon < 0 else ch
    deg = int(alon)
    mins = round((alon - deg) * 6000)
    m, h = mins // 100, mins % 100
    if deg < 10:
        dc = deg + 118
    elif deg < 100:
        dc = deg + 28
    elif deg < 110:
        dc = deg + 8
    else:
        dc = deg - 72
    mc = m + 28 if m >= 10 else m + 88
    info = b'`' + bytes([dc, mc, h + 28]) + bytes([28, 28, 28]) + symbol[1:2] + symbol[0:1] + rest
    return dest, info


def e6(x):
    return int(round(x * 1e6))


def cases():
    out = []
    # uncompressed, no time; course/speed extension dropped
    out.append((frame('BG8AM-9', 'APOG77', b'!4349.77N/07933.25W>123/045OpenDMR test'),
                ('BG8AM-9', 43829500, -79554167, '/>', 'OpenDMR test')))
    # with time, south / east, PHG dropped
    out.append((frame('VK2ABC', 'APRS', b'@092345z3351.50S\\15112.25E#PHG5132 Sydney digi', ('WIDE1-1',)),
                ('VK2ABC', -33858333, 151204167, '\\#', 'Sydney digi')))
    # compressed (APRS 1.0.1 chapter 9 example: 49 30' N, 72 45' W)
    out.append((frame('N0CALL', 'APRS', b'!/5L!!<*e7>7P[compressed'), ('N0CALL', 49500000, -72750001, '/>', 'compressed')))
    # Mic-E north / west, Kenwood marks; south / east, Yaesu suffix; under 10 degrees
    for lat, lon, rest, text in ((43.8295, -79.5542, b'>OpenDMR mobile=', 'OpenDMR mobile'),
                                 (-33.8583, 151.2042, b'`"4T}Hello_%', 'Hello'),
                                 (1.2833, 103.85, b']SG=', 'SG'),
                                 (51.5, -0.1167, b'>London', 'London')):
        dest, info = mic_e(lat, lon, rest)
        out.append((frame('BH3XYZ-7', dest, info), ('BH3XYZ-7', e6(lat), e6(lon), '/>', text)))
    # status, with and without time; UTF-8 text cut on a character
    out.append((frame('BG8AM', 'APRS', b'>On air 438.500'), ('BG8AM', 0, 0, '..', 'On air 438.500')))
    out.append((frame('BG8AM', 'APRS', b'>092345zNet tonight'), ('BG8AM', 0, 0, '..', 'Net tonight')))
    zh = ('测试' * 20).encode()
    out.append((frame('BG8AM', 'APRS', b'>' + zh), ('BG8AM', 0, 0, '..', '测试' * 7 + '测')))
    # a message (its id dropped); an ack, telemetry, an object, too short: not kept
    out.append((frame('BG8AM', 'APRS', b':VA3BPF   :Hello there{12'), ('BG8AM', 0, 0, '..', 'Hello there')))
    out.append((frame('BG8AM', 'APRS', b':VA3BPF   :ack12'), None))
    out.append((frame('BG8AM', 'APRS', b':BG8AM    :PARM.Volts'), None))
    out.append((frame('BG8AM', 'APRS', b';LEADER   *092345z4903.50N/07201.75W>'), None))
    out.append((frame('BG8AM', 'APRS', b':VA3'), None))
    out.append((b'\x00' * 10, None))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gcc', default='C:/msys64/ucrt64/bin/gcc.exe')
    a = ap.parse_args()
    src = os.path.join(ROOT, 'src', 'services')
    exe = os.path.join(tempfile.gettempdir(), 'aprs_parse_pc.exe')
    env = dict(os.environ, PATH=os.path.dirname(a.gcc) + os.pathsep + os.environ['PATH'])
    subprocess.check_call([a.gcc, '-O2', '-Wall', '-Wextra', '-I', src, '-o', exe,
                           os.path.join(HERE, 'c', 'aprs_parse_pc.c'), os.path.join(src, 'aprs_parse.c')], env=env)
    cs = cases()
    r = subprocess.run([exe], input=''.join(f.hex() + '\n' for f, _ in cs).encode(), capture_output=True, check=True)
    ok = 0
    for (f, want), line in zip(cs, r.stdout.decode('utf-8').splitlines()):
        if want is None:
            good = line == '-'
        else:
            parts = line.split('|', 4)
            good = (len(parts) == 5 and parts[0] == want[0] and abs(int(parts[1]) - want[1]) <= 200 and
                    abs(int(parts[2]) - want[2]) <= 200 and parts[3] == want[3] and parts[4] == want[4])
        ok += good
        print('%s  %s' % ('ok    ' if good else 'FAILED', line), '' if good else '(want %s)' % (want,))
    print('%d / %d' % (ok, len(cs)))
    sys.exit(0 if ok == len(cs) else 1)


if __name__ == '__main__':
    main()
