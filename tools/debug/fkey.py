#!/usr/bin/env python3
"""Key events for our firmware over the cable: the command line's "key" and "knob" (docs/cli.md); no ELF needed.

  py tools/debug/fkey.py down down green          a press and a release each (UP / DOWN / LEFT / RIGHT / GREEN / RED /
                                                  0 - 9 / STAR / HASH / SK1 / SK2 / PTT)
  py tools/debug/fkey.py long:green               press, long, release (long)
  py tools/debug/fkey.py sk2+down                 with SK2 held (modifiers)
  py tools/debug/fkey.py rot:3 rot:-1             the knob
The port: DM32_PORT (default COM6).
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from radio import Radio  # noqa: E402


def main():
    radio = Radio(os.environ.get('DM32_PORT', 'COM6'))
    for arg in sys.argv[1:]:
        arg = arg.lower()
        if arg.startswith('rot:'):
            radio.knob(int(arg[4:]))
            continue
        long_press = arg.startswith('long:')
        name = arg[5:] if long_press else arg
        mod = None
        if '+' in name:
            mod, name = name.split('+', 1)
        radio.key(name, long=long_press, mod=mod)
        time.sleep(0.05)


if __name__ == '__main__':
    main()
