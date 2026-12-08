"""Compile the actual mode-key, details, CLI and Channel-to-VFO actions with UI I/O stubbed."""
import argparse
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent


def part(s, start, end):
    a = s.index(start)
    return s[a:s.index(end, a + len(start))]


def actions(src):
    def read(path):
        return (src / path).read_text(encoding='utf-8')

    cp = read('services/codeplug.c')
    cli = read('app/cli_ui.c')
    quick = read('app/quick_menu.c')
    details = read('app/channel_details.c')
    home = read('app/vfo_screen.c')

    return '\n'.join((
        part(cp, 'static const uint8_t mode_order', '// opendmr_mode:'),
        part(cp, '#define MODE_ORDER', 'const char *codeplug_mode_name('),
        part(cp, 'uint8_t codeplug_mode_step(', 'static void channel_from_codeplug('),
        part(cli, '#define SET_RX ', 'static cli_set_t pending;'),
        part(cli, 'static void apply_values(', 'bool cli_apply_set('),
        part(home, 'static void toggle_mode(void)\n{', '// DMR: manual timeslot'),
        'static void home_menu(const ui_event_t *ev) {\n'
        + '    if (ev->type == UI_EVENT_KEY_PRESS) green_down = true;\n'
        + '    switch (ev->key) {\n' + part(home, '        case UI_KEY_GREEN:\n', '        case UI_KEY_RED:').replace('return false;', 'return;')
        + '    default: break;\n    }\n}',
        'static bool home_ptt(const ui_event_t *ev) {\n'
        + part(home, '    if ((ev->type == UI_EVENT_KEY_PRESS) && (ev->key == UI_KEY_PTT)) {',
               '    redraw = handle_event(ev);') + '    return false;\n}',
        part(quick, '#define NAME_OFFSET', '#define VALUE_SIZE'),
        part(quick, 'static void channel_to_vfo(void)\n{', '// The VFO in use into'),
        'static void change_details_mode(int direction) {\n'
        '    enum { ITEM_MODE };\n    switch (ITEM_MODE) {\n' +
        part(details, '        case ITEM_MODE:', '        case ITEM_COLOUR_CODE:') + '    }\n}\n',
    ))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('source', type=Path)
    ap.add_argument('--cc', default='gcc')
    ap.add_argument('--zig', action='store_true')
    a = ap.parse_args()
    src = a.source.resolve() / 'src'
    cc = [a.cc, 'cc'] if a.zig else [a.cc]
    if a.zig and os.name == 'nt':
        cc.extend(['-target', 'x86_64-windows-gnu'])
    with TemporaryDirectory(dir=HERE, prefix='nx96-vfo-') as tmp:
        d = Path(tmp)
        (d / 'nxdn96_vfo_test.inc').write_text(actions(src), encoding='utf-8')
        out = d / ('vfo.exe' if os.name == 'nt' else 'vfo')
        r = subprocess.run([*cc, '-O2', '-Wall', '-Wextra', '-Werror', '-I', str(d), '-I', str(src / 'services'),
                            str(HERE / 'test_nxdn96_vfo.c'), '-o', str(out)])
        return 2 if r.returncode else subprocess.run([str(out)], cwd=d).returncode


if __name__ == '__main__':
    raise SystemExit(main())
