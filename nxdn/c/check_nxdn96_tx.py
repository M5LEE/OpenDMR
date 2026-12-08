"""Offline NXDN96 EHR encoder check: Forum vectors and a separate Python decoder."""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / 'py'))
import l2  # noqa: E402
import tx  # noqa: E402

FRAME = 192
# TS 1-A 4.4.3: optional 4-symbol training repeats, then the fixed 12 symbols.
PREAMBLE = bytes((1, 1, 3, 3)) * 3 + bytes((0x5775FD >> s) & 3 for s in range(22, -1, -2))
LEVEL = np.array([1, 3, -1, -3])
TONE = bytes.fromhex('CEA8FE83ACC458200A')
# TS 2-B v1.2 6.7.5, 9600 bps/EHR, Table 6.7-12, patterns 7-9.
# SHA-256 prefixes of packed scrambled air frames (header, VCH, FACCH1, VCH, FACCH1, release).
FORUM = (
    (0x0001, 1, 'f525ecc0b5dab6b1 7fd798d95e856f74 d579e03676bda11f fc20c1a98c070722 0032478102aeac44 54f8d1fa91e76e43'),
    (0x7FF8, 32, '801e5f027ae53b4a 996514d5be8a65eb c91bf9b8b9dfa401 d1ec7b13f599bf75 ebaa784c6f43bc75 8ea30a09dd4913cc'),
    (0xFFEF, 63, '6e49bd9ad29b5d8c b4a3bffc60e32165 015c3e73b9952f95 d660fc668e13981a 9aaebf57434ac9f3 970f094fa95075f6'),
)


def split(stream, nvoice):
    assert set(stream) <= {0, 1, 2, 3}, 'invalid dibits'
    wanted = 2 + 2 * ((nvoice + 3) // 4)
    assert len(stream) == len(PREAMBLE) + wanted * FRAME, (
        f'{nvoice} AMBE frames: expected {wanted} NXDN96 frames and 24 preamble symbols; got {len(stream)} symbols')
    assert stream[:len(PREAMBLE)] == PREAMBLE, 'NXDN96 preamble pattern differs'
    return [stream[i:i + FRAME] for i in range(len(PREAMBLE), len(stream), FRAME)]


def pack(d):
    return bytes((a << 6) | (b << 4) | (c << 2) | e for a, b, c, e in zip(d[::4], d[1::4], d[2::4], d[3::4]))


def check_decode(stream, voice, src, dst, ran, call_type):
    # Parse the C stream using the pre-existing independent Python PN/Viterbi/CRC implementations.
    frames = split(stream, len(voice))
    padded = voice + voice[-1:] * (-len(voice) % 4)
    vcall = l2.vcall(src, dst, call_type=call_type, mode=2).ljust(10, b'\x00')
    rel = l2.tx_rel(src, dst, call_type=call_type).ljust(10, b'\x00')
    parts = l2.bits_of(vcall)[:72]
    pn = tx.scrambler(0)
    for i, base in enumerate(frames):
        assert LEVEL[list(base[:10])].tolist() == tx.FSW, f'frame {i}: FSW'
        d = np.frombuffer(base[10:], np.uint8) ^ (2 * pn)
        s = LEVEL[d]
        border = i in (0, len(frames) - 1)
        part = (i - 1) % 4
        lich = 0x40 if border else 0x50 if part & 1 else 0x56
        assert s[:8].tolist() == tx.lich_symbols(lich), f'frame {i}: LICH'
        sr, data, valid = l2.sacch(s[8:38])
        assert valid and sr == (ran if border else ((3 - part) << 6) | ran), f'frame {i}: SACCH RAN/SR/CRC'
        expected = l2.bits_of(b'\x10\x00\x00')[:18] if border else parts[part * 18:(part + 1) * 18]
        assert data == expected, f'frame {i}: SACCH message'
        if border or part & 1:
            for j in (38, 110):
                decoded, valid = l2.facch1(s[j:j + 72])
                assert valid and l2.to_bytes(decoded) == (rel if i == len(frames) - 1 else vcall), f'frame {i}: FACCH1'
        else:
            k = 4 * ((i - 1) // 2)
            assert pack(d[38:]) == b''.join(padded[k:k + 4]), f'frame {i}: AMBE missing/reordered'


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('--cc', default='gcc')
    p.add_argument('--zig', action='store_true')
    a = p.parse_args()
    service = a.source.resolve() / 'src' / 'services'
    cc = [a.cc, 'cc'] if a.zig else [a.cc]
    if a.zig and os.name == 'nt':
        cc += ['-target', 'x86_64-windows-gnu']
    with TemporaryDirectory(dir=HERE, prefix='nx96-tx-') as tmp:
        d = Path(tmp)
        exe = d / ('tx.exe' if os.name == 'nt' else 'tx')
        data = d / 'voice.bit'
        subprocess.run([*cc, '-O2', '-Wall', '-Wextra', '-Werror', '-I', str(service),
                        str(HERE / 'test_nxdn96_tx.c'), str(service / 'nxdn_core.c'),
                        str(service / 'fsk4.c'), '-lm', '-o', str(exe)], check=True)

        def transmit(voice, src, dst, ran, kind):
            data.write_bytes(b''.join(voice))
            return subprocess.run([str(exe), str(data), str(src), str(dst), str(ran), str(kind)], check=True,
                                  capture_output=True, timeout=5).stdout

        for i, (addr, ran, hashes) in enumerate(FORUM, 7):
            sent = transmit([TONE] * 8, addr, addr, ran, 1)
            air = split(sent, 8)
            got = [hashlib.sha256(pack(frame)).hexdigest()[:16] for frame in air]
            assert got == hashes.split(), f'TS 2-B pattern {i}\nactual   {" ".join(got)}\nexpected {hashes}'
            print(f'TS 2-B pattern {i}: six complete frames match')
        for n in (0, 1, 3, 4, 8, 45):
            data_bytes = hashlib.shake_256(b'NXDN96 offline VCH order').digest(n * 9)
            voice = [data_bytes[k:k + 9] for k in range(0, len(data_bytes), 9)]
            for src, dst, ran, kind in ((1, 65535, 63, 1), (0xFEDC, 0xABCD, 0, 4)):
                check_decode(transmit(voice, src, dst, ran, kind), voice, src, dst, ran, kind)
        print('12 independent Python-decode cases: header, voice/control alternation, RAN, late-entry SACCH, release')


if __name__ == '__main__':
    main()
