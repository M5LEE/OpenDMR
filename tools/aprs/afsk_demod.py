"""AFSK 1200 (Bell 202) APRS frames decoded from an 8 kHz recording of the FM discriminator: the prototype of the
firmware's APRS receiver (#366, services/aprs_radio.c).

Bell 202: mark (1) 1200 Hz, space (0) 2200 Hz, 1200 baud. AX.25 / HDLC: NRZI (a 0 changes the tone, a 1 keeps it),
flags 0x7E, a 0 stuffed after five 1s, bytes least significant bit first, FCS = CRC-16/X.25 over the frame (the good
residue 0xF0B8). APRS: the AX.25 UI frame's information field (APRS 1.0.1).

The demodulator: the tones' energies over one bit (quadrature mixers, a moving sum), their normalised difference, a
digital PLL on its zero crossings for the bit clock, several space/mark gain ratios side by side (the transmitter's
pre-emphasis and the receiver's filters tilt the two tones, as Dire Wolf's multiple slicers handle).

  python tools/aprs/afsk_demod.py capture.npy        decode a recording (int16 samples, 8 kHz)
  python tools/aprs/afsk_demod.py --selftest         synthetic frames through the demodulator
"""
import argparse
import sys

import numpy as np

RATE = 8000
BAUD = 1200
MARK = 1200.0
SPACE = 2200.0
GAINS = (0.5, 0.7, 1.0, 1.4, 2.0)  # space energy x this, one slicer each


def crc_x25(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0x8408 if crc & 1 else crc >> 1
    return crc


def tone_energies(x):
    """Mark and space energies per sample (one bit's window)."""
    n = np.arange(len(x))
    window = int(round(RATE / BAUD))  # 7 samples
    kernel = np.ones(window)
    out = []
    for f in (MARK, SPACE):
        i = np.convolve(x * np.cos(2 * np.pi * f * n / RATE), kernel, 'same')
        q = np.convolve(x * np.sin(2 * np.pi * f * n / RATE), kernel, 'same')
        out.append(i * i + q * q)
    return out


def slice_bits(d):
    """Bits (after NRZI) from the soft mark-minus-space signal d: a digital PLL keeps the tone changes at phase 0 and
    the bit is read at phase 0.5, its middle."""
    step = BAUD / RATE
    phase = 0.0
    last_sign = d[0] > 0
    last_tone = None
    bits = []
    for v in d:
        sign = v > 0
        if sign != last_sign:
            error = phase if phase < 0.5 else phase - 1.0
            phase -= 0.3 * error  # pull the change towards phase 0
            last_sign = sign
        before = phase
        phase += step
        if before < 0.5 <= phase:
            if last_tone is not None:
                bits.append(1 if sign == last_tone else 0)
            last_tone = sign
        if phase >= 1.0:
            phase -= 1.0
    return bits


def hdlc_frames(bits):
    """Frames (bytes, CRC checked) between flags: the bits unstuffed into acc; a flag (0 111111 0) ends a frame,
    whose last 7 bits in acc were the flag's own."""
    frames = []
    acc = []
    ones = 0
    in_frame = False
    for b in bits:
        if b:
            ones += 1
            if ones >= 7:  # abort or idle
                in_frame = False
                acc = []
                continue
            acc.append(1)
            continue
        if ones == 6:  # a flag
            body = acc[:-7]
            if in_frame and len(body) >= 17 * 8 and len(body) % 8 == 0:
                data = bytes(sum(body[i + k] << k for k in range(8)) for i in range(0, len(body), 8))
                if crc_x25(data) == 0xF0B8:
                    frames.append(data[:-2])
            in_frame = True
            acc = []
            ones = 0
            continue
        if ones == 5:  # a stuffed 0
            ones = 0
            continue
        ones = 0
        acc.append(0)
        if len(acc) > 8 * 400:
            in_frame = False
            acc = []
    return frames


def demodulate(x):
    """All CRC-good frames in x (int16 or float), any slicer; duplicates once."""
    x = np.asarray(x, dtype=float)
    x = x - np.convolve(x, np.ones(64) / 64, 'same')  # DC and hum away
    mark, space = tone_energies(x)
    found = []
    for g in GAINS:
        d = (mark - g * space) / (mark + g * space + 1e-9)
        for f in hdlc_frames(slice_bits(d)):
            if f not in found:
                found.append(f)
    return found


def ax25_text(frame):
    """'SRC>DST,PATH:info' as APRS tools write it."""
    def address(a):
        call = ''.join(chr(c >> 1) for c in a[:6]).strip()
        ssid = (a[6] >> 1) & 0x0F
        return call + ('-%d' % ssid if ssid else ''), bool(a[6] & 1), bool(a[6] & 0x80)
    addresses = []
    i = 0
    while i + 7 <= len(frame):
        name, last, used = address(frame[i:i + 7])
        addresses.append((name, used))
        i += 7
        if last:
            break
    if len(addresses) < 2 or i + 2 > len(frame):
        return frame.hex()
    dst, src = addresses[0][0], addresses[1][0]
    path = ','.join(n + ('*' if u else '') for n, u in addresses[2:])
    info = frame[i + 2:].decode('latin-1')
    return '%s>%s%s:%s' % (src, dst, (',' + path) if path else '', info)


# ---- synthetic frames (self test) ----

def frame_bits(info, src='N0CALL', dst='APZODM', flags=32):
    def addr(call, last):
        c = call.ljust(6)[:6]
        return bytes([ord(ch) << 1 for ch in c]) + bytes([(ord('0') << 1) | (1 if last else 0)])
    body = addr(dst, False) + addr(src, True) + b'\x03\xF0' + info.encode('latin-1')
    fcs = crc_x25(body) ^ 0xFFFF
    body += bytes([fcs & 0xFF, fcs >> 8])
    bits = []
    for _ in range(flags):
        bits += [(0x7E >> k) & 1 for k in range(8)]
    ones = 0
    for byte in body:
        for k in range(8):
            b = (byte >> k) & 1
            bits.append(b)
            ones = ones + 1 if b else 0
            if ones == 5:
                bits.append(0)
                ones = 0
    for _ in range(3):
        bits += [(0x7E >> k) & 1 for k in range(8)]
    return bits


def afsk(bits, tilt_db=0.0):
    """NRZI then continuous-phase AFSK at RATE; the space tone tilt_db louder (pre-emphasis)."""
    tone = True
    phase = 0.0
    out = []
    t = 0.0
    space_gain = 10 ** (tilt_db / 20)
    for b in bits:
        if b == 0:
            tone = not tone
        t += RATE / BAUD
        while len(out) < int(round(t)):
            f = MARK if tone else SPACE
            phase += 2 * np.pi * f / RATE
            out.append(np.sin(phase) * (1.0 if tone else space_gain))
    return np.array(out)


def selftest():
    rng = np.random.default_rng(1)
    info = '!4339.19N/07923.03W>OpenDMR RX test'
    ok = 0
    cases = [(tilt, snr) for tilt in (-6, 0, 6) for snr in (20, 12, 8)]
    for tilt, snr in cases:
        sig = afsk(frame_bits(info), tilt)
        sig = np.concatenate([np.zeros(800), sig, np.zeros(800)])
        noise = rng.normal(0, np.sqrt(np.mean(sig ** 2)) / 10 ** (snr / 20), len(sig))
        x = (sig + noise + 0.3) * 8000  # a DC offset as the discriminator has
        frames = demodulate(x)
        good = any(ax25_text(f).endswith(info) for f in frames)
        ok += good
        print('tilt %+d dB, SNR %2d dB: %s' % (tilt, snr, ax25_text(frames[0]) if frames else 'nothing'))
    print('%d / %d decoded' % (ok, len(cases)))
    return ok == len(cases)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('capture', nargs='?')
    ap.add_argument('--selftest', action='store_true')
    a = ap.parse_args()
    if a.selftest:
        sys.exit(0 if selftest() else 1)
    if not a.capture:
        ap.error('a capture or --selftest')
    x = np.load(a.capture)
    frames = demodulate(x)
    for f in frames:
        print(ax25_text(f))
    print('%d frame(s)' % len(frames))


if __name__ == '__main__':
    main()
