#!/usr/bin/env python3
"""Screenshot of our firmware (src/), saved as a PNG. The firmware draws the screen in strips of 64 rows in true colour
(drivers/framebuffer.c, fb_window_buffer, native RGB565): for each strip the tool asks the UI to hold it after its
flush (fb_capture_strip, ui.c capture_hold()), makes it draw ('D' 'h'), reads the strip and lets it go. The UI
stands still a few seconds a strip (30 KB at 115200 baud).

  py tools/debug/fshot.py shot.png [--port COM6] [--scale 2]
"""
import argparse
import os
import subprocess
import sys
import time

from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dm32dbg  # noqa: E402

ELF = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'src', 'build',
                   'opendmr.elf')
WIDTH, HEIGHT = 240, 320
STRIP = 64
STRIPS = (HEIGHT + STRIP - 1) // STRIP


def symbols(elf=ELF):
    sym = {}
    for line in subprocess.run([dm32dbg.NM, elf], capture_output=True, text=True).stdout.splitlines():
        p = line.split()
        if len(p) == 3:
            sym[p[2]] = int(p[0], 16)
    return sym


def rgb(c):
    c = ((c & 0xFF) << 8) | (c >> 8)  # native colours are byte swapped BGR565 (panel.c panel_rgb888_to_native())
    return (c & 0x1F) * 255 // 31, ((c >> 5) & 0x3F) * 255 // 63, ((c >> 11) & 0x1F) * 255 // 31


def capture(radio, sym):
    """The screen as a PIL image, strip by strip"""
    img = Image.new('RGB', (WIDTH, HEIGHT))
    px = img.load()
    for strip in range(STRIPS):
        radio.value_write(sym['fb_capture_strip'], 4, strip)
        try:
            radio.cli('redraw')  # draw again (the command line, docs/cli.md)
            end = time.time() + 3
            while radio.value_read(sym['fb_capture_held'], 4) != strip:
                if time.time() > end:
                    raise RuntimeError('strip %d not held: the firmware without strips?' % strip)
                time.sleep(0.02)
            rows = min(STRIP, HEIGHT - strip * STRIP)
            data = b''
            for a in range(0, rows * WIDTH * 2, 512):
                data += radio.mem_read(sym['fb_window_buffer'] + a, min(512, rows * WIDTH * 2 - a))
        finally:
            radio.value_write(sym['fb_capture_strip'], 4, STRIPS)  # let it go
        for i in range(rows * WIDTH):
            px[i % WIDTH, strip * STRIP + i // WIDTH] = rgb(data[2 * i] | (data[2 * i + 1] << 8))
    return img


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out')
    ap.add_argument('--port', default='COM6')
    ap.add_argument('--scale', type=int, default=1)
    args = ap.parse_args()

    radio = dm32dbg.Radio(args.port)
    img = capture(radio, symbols())
    if args.scale > 1:
        img = img.resize((WIDTH * args.scale, HEIGHT * args.scale), Image.NEAREST)
    img.save(args.out)
    print(args.out)


if __name__ == '__main__':
    main()
