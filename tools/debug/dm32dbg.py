#!/usr/bin/env python3
"""Debug commands for the DM-32 running our firmware, over the programming cable: the command line's
mem / call / fd / fm commands ('D' 't', docs/cli.md), info by the CPS's read.

The firmware side is src/app/cli_debug.c. Works with release and debug builds.

Examples:
  py dm32dbg.py info
  py dm32dbg.py fdr 0x0c                  FD6818 register read (from the chip)
  py dm32dbg.py fda --save chip.txt      FD6818 registers 0x00-0x7f read from the chip in one request, saved to a file
  py dm32dbg.py fdcdiff silent.txt ok.txt compare two saved files (fda)
  py dm32dbg.py mr 0x11000128 16         memory read (bytes); --width 1/2/4 reads values with that access width
  py dm32dbg.py mr hrc 64                 addresses can also be symbols of the firmware ELF (--elf)
  py dm32dbg.py mw 0x11000400 0xc3        memory write, 32 bit by default, --width 1/2/4
  py dm32dbg.py mwb 0x30000 "01 02 03"    write bytes
  py dm32dbg.py bits 0x11000080 0x10 0    read-modify-write: clear (value 0) or set the bits of the mask, --width
  py dm32dbg.py call trxSetRxCSS 0 0x8023 call a firmware function with up to 4 arguments, prints r0
  py dm32dbg.py reboot                    restart the radio (jump to the bootloader entry)
"""
import argparse
import struct
import sys
import time

import os
import subprocess

import serial

HERE = os.path.dirname(os.path.abspath(__file__))
ELF = os.path.join(HERE, '..', '..', 'src', 'build', 'opendmr.elf')
NM = os.path.join(HERE, '..', '..', 'toolchain', 'MinGW', 'csky-elfabiv2-tools', 'bin', 'csky-elfabiv2-nm.exe')


class Radio:
    def __init__(self, port):
        self.p = serial.Serial(port, 115200, timeout=0.5)
        time.sleep(0.2)

    def request(self, data, reply_header, reply_length, timeout=1.5, retries=3):
        """Send a request and return the reply (reply_length bytes starting with reply_header), skipping log text."""
        for _ in range(retries):
            self.p.reset_input_buffer()
            self.p.write(data)
            buf = b''
            end = time.time() + timeout
            while time.time() < end:
                buf += self.p.read(max(1, self.p.in_waiting))
                i = buf.find(reply_header)
                if i >= 0 and len(buf) - i >= reply_length:
                    return buf[i:i + reply_length]
            time.sleep(0.2)
        raise RuntimeError('no reply to %r' % data[:2])

    def cli(self, line, timeout=2.0, retries=3):
        """A command line ('D' 't', docs/cli.md): its reply as bytes (text, or "mem read"'s bytes); RuntimeError on
        "error: ..." or no reply"""
        data = line.encode()
        for _ in range(retries):
            self.p.reset_input_buffer()
            self.p.write(b'Dt' + struct.pack('>H', len(data)) + data)
            buf = b''
            end = time.time() + timeout
            while time.time() < end:
                buf += self.p.read(max(1, self.p.in_waiting))
                i = buf.find(b'Dt')
                if i >= 0 and len(buf) - i >= 4:
                    n = struct.unpack('>H', buf[i + 2:i + 4])[0]
                    if len(buf) - i >= 4 + n:
                        reply = buf[i + 4:i + 4 + n]
                        if reply.startswith(b'error: ') and not line.startswith('mem read'):
                            raise RuntimeError('%s: %s' % (line, reply.decode(errors='replace').strip()))
                        return reply
            time.sleep(0.2)
        raise RuntimeError('no reply to %r (a firmware without the command line?)' % line)

    def values(self, line):
        """A command whose reply is key=value lines, as a dict of strings"""
        text = self.cli(line).decode(errors='replace')
        return dict(l.split('=', 1) for l in text.splitlines() if '=' in l)

    def fd_read(self, reg):
        return self.fd_read_range(reg, 1)[reg]

    def fd_read_range(self, first, count):
        return {int(k, 16): int(v, 16) for k, v in self.values('fd read %d %d' % (first, count)).items()}

    def fm_read(self, reg):
        return int(self.values('fm read %d' % reg)['value'], 16)

    def fm_write(self, reg, value):
        self.cli('fm write %d %d' % (reg, value))

    def mem_read(self, address, length):
        out = b''
        while len(out) < length:  # a reply holds about 1.5 KB
            n = min(1024, length - len(out))
            out += self.cli('mem read 0x%x %d' % (address + len(out), n))[:n]
        return out

    def mem_write_bytes(self, address, data):
        for at in range(0, len(data), 256):
            self.cli('mem write 0x%x %s' % (address + at, data[at:at + 256].hex()))

    def value_read(self, address, width):
        return int(self.values('mem get 0x%x %d' % (address, width))['value'], 16)

    def value_write(self, address, width, value):
        self.cli('mem set 0x%x %d 0x%x' % (address, width, value & 0xFFFFFFFF))

    def bits(self, address, width, mask, value):
        r = self.values('mem bits 0x%x %d 0x%x 0x%x' % (address, width, mask & 0xFFFFFFFF, value & 0xFFFFFFFF))
        return int(r['old'], 16), int(r['new'], 16)

    def call(self, address, args):
        # Sent once: a called function may not return (a reboot), and sending it again would run it again
        words = ' '.join('0x%x' % (a & 0xFFFFFFFF) for a in list(args)[:4])
        return int(self.values_once('call 0x%x %s' % (address, words))['r0'], 16)

    def values_once(self, line):
        text = self.cli(line, retries=1).decode(errors='replace')
        return dict(l.split('=', 1) for l in text.splitlines() if '=' in l)

    def flash_write(self, address, data):
        for at in range(0, len(data), 256):
            self.cli('flash write 0x%x %s' % (address + at, data[at:at + 256].hex()))

    def reboot(self):
        data = b'reboot'
        self.p.write(b'Dt' + struct.pack('>H', len(data)) + data)  # no reply: the radio restarts
        self.p.flush()

    def info(self):
        r = self.request(b'R' + bytes([9]) + struct.pack('>IH', 0, 64), b'R\x00', 3 + 46)
        d = r[3:]
        struct_version, radio_type = struct.unpack('<II', d[:8])
        return {'structVersion': struct_version, 'radioType': radio_type,
                'git': d[8:24].split(b'\0')[0].decode(errors='replace'),
                'build': d[24:40].split(b'\0')[0].decode(errors='replace'),
                'flashId': hex(struct.unpack('<I', d[40:44])[0])}



class Symbols:
    """Firmware symbols from the ELF (csky nm), so addresses can be given by name."""
    def __init__(self, elf):
        self.elf = elf
        self.table = None

    def resolve(self, text):
        try:
            return int(text, 0)
        except ValueError:
            pass
        if self.table is None:
            self._load()
        if text not in self.table:
            raise SystemExit('unknown symbol %s' % text)
        return self.table[text]

    def size(self, name):
        """A symbol's size in bytes (nm -S): the length of a ring, which the build decides (src/Makefile DEBUG)."""
        self.resolve(name)
        return self.sizes.get(name, 0)

    def _load(self):
        if not os.path.exists(self.elf):
            raise SystemExit('no ELF %s (use --elf)' % self.elf)
        try:
            r = subprocess.run([NM, '-S', self.elf], capture_output=True, text=True)
        except OSError as e:
            raise SystemExit('%s: %s (dm32dbg.NM)' % (NM, e)) from None
        if r.returncode != 0:
            raise SystemExit('%s -S %s failed: %s' % (NM, self.elf, r.stderr.strip()))
        out = r.stdout
        self.table, self.sizes = {}, {}
        for line in out.splitlines():
            parts = line.split()
            if len(parts) == 3:  # address, type, name
                self.table[parts[2]] = int(parts[0], 16)
            elif len(parts) == 4:  # address, size, type, name
                self.table[parts[3]] = int(parts[0], 16)
                self.sizes[parts[3]] = int(parts[1], 16)


def read_cache_file(path):
    cache = {}
    for line in open(path):
        if '=' in line:
            reg, value = line.split('=')
            cache[int(reg, 16)] = int(value, 16)
    return cache


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--port', default='COM6')
    ap.add_argument('--elf', default=ELF,
                    help='firmware ELF for symbol names (the one flashed)')
    sub = ap.add_subparsers(dest='cmd', required=True)
    sub.add_parser('info')
    sub.add_parser('reboot')
    s = sub.add_parser('fdr'); s.add_argument('reg', type=lambda x: int(x, 0))
    s = sub.add_parser('fda'); s.add_argument('--save')
    s.add_argument('--first', type=lambda x: int(x, 0), default=0); s.add_argument('--count', type=lambda x: int(x, 0), default=0x80)
    s = sub.add_parser('fdcdiff'); s.add_argument('a'); s.add_argument('b')
    s = sub.add_parser('mr'); s.add_argument('addr'); s.add_argument('length', type=lambda x: int(x, 0), nargs='?', default=4)
    s.add_argument('--width', type=int, choices=(1, 2, 4))
    s = sub.add_parser('mw'); s.add_argument('addr'); s.add_argument('value', type=lambda x: int(x, 0))
    s.add_argument('--width', type=int, choices=(1, 2, 4), default=4)
    s = sub.add_parser('mwb'); s.add_argument('addr'); s.add_argument('data', help='hex bytes, e.g. "01 02 ff"')
    s = sub.add_parser('bits'); s.add_argument('addr'); s.add_argument('mask', type=lambda x: int(x, 0))
    s.add_argument('value', type=lambda x: int(x, 0)); s.add_argument('--width', type=int, choices=(1, 2, 4), default=4)
    s = sub.add_parser('call'); s.add_argument('addr'); s.add_argument('args', nargs='*', type=lambda x: int(x, 0))
    args = ap.parse_args()

    if args.cmd == 'fdcdiff':
        a, b = read_cache_file(args.a), read_cache_file(args.b)
        for reg in sorted(set(a) | set(b)):
            if a.get(reg) != b.get(reg):
                fa = '%04x' % a[reg] if reg in a else '----'
                fb = '%04x' % b[reg] if reg in b else '----'
                print('%02x: %s %s' % (reg, fa, fb))
        return

    radio = Radio(args.port)
    symbols = Symbols(args.elf)
    if args.cmd == 'info':
        print(radio.info())
    elif args.cmd == 'reboot':
        radio.reboot()
        print('reboot sent')
    elif args.cmd == 'fdr':
        print('%02x=%04x' % (args.reg, radio.fd_read(args.reg)))
    elif args.cmd == 'fda':
        values = radio.fd_read_range(args.first, args.count)
        lines = ['%02x=%04x' % (reg, value) for reg, value in sorted(values.items())]
        print(' '.join(lines))
        if args.save:
            open(args.save, 'w').write('\n'.join(lines) + '\n')
            print('saved', args.save)
    elif args.cmd == 'mr':
        addr = symbols.resolve(args.addr)
        if args.width:
            for a in range(addr, addr + args.length, args.width):
                print('%08x: %0*x' % (a, args.width * 2, radio.value_read(a, args.width)))
        else:
            data = radio.mem_read(addr, args.length)
            for i in range(0, len(data), 16):
                print('%08x: %s' % (addr + i, data[i:i + 16].hex(' ')))
    elif args.cmd == 'mw':
        addr = symbols.resolve(args.addr)
        radio.value_write(addr, args.width, args.value)
        print('%08x=%0*x written, read back %0*x' % (addr, args.width * 2, args.value, args.width * 2,
                                                       radio.value_read(addr, args.width)))
    elif args.cmd == 'mwb':
        addr = symbols.resolve(args.addr)
        data = bytes.fromhex(args.data)
        radio.mem_write_bytes(addr, data)
        print('%d bytes written at %08x' % (len(data), addr))
    elif args.cmd == 'bits':
        addr = symbols.resolve(args.addr)
        old, new = radio.bits(addr, args.width, args.mask, args.value)
        print('%08x: %0*x -> %0*x' % (addr, args.width * 2, old, args.width * 2, new))
    elif args.cmd == 'call':
        addr = symbols.resolve(args.addr)
        print('r0=%08x' % radio.call(addr, args.args))


if __name__ == '__main__':
    sys.exit(main())
