"""Test actual radio-task admission for a temporary NXDN96 PTT without device access."""
import argparse
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent


def part(s, start, end):
    at = s.index(start)
    return s[at:s.index(end, at + len(start))]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('--cc', default='gcc')
    p.add_argument('--zig', action='store_true')
    a = p.parse_args()
    service = a.source.resolve() / 'src' / 'services'
    radio = (service / 'radio.c').read_text(encoding='utf-8')
    variables = '// The NXDN96 PTT screen'
    admit = 'static bool ptt96_matches'
    token_api = 'bool radio_transmit_nxdn96(' in radio
    src = ('#include <stdio.h>\n#include "codeplug.h"\n#include "radio.h"\n#include "radio_fsm.h"\n'
           'static struct { codeplug_channel_t channel, requested; bool has_channel, has_requested, has_new_channel,\n'
           '   ptt_down, tx_without_tones, is_scanning, dual_watch, nxdn_running;\n'
           '   const struct backend *tx[3]; } rs;\n'
           'static uint32_t ptt = 1;\n'
           + ('static bool input_nxdn96_ptt_valid(uint32_t press) { return press && press == ptt; }\n'
              'static bool nxdn_radio_arm96(uint32_t press) { return input_nxdn96_ptt_valid(press); }\n' if token_api else
              'static bool input_manual_ptt_held(void) { return ptt != 0; }\n'
              'static bool nxdn_radio_arm96(void) { return input_manual_ptt_held(); }\n') +
           'static bool can_start(void) { return true; }\n'
           'static void radio_wake(void) {}\n'
           'void radio_monitor(const codeplug_channel_t *c) { (void)c; }\n'
           'static const struct backend {bool (*can_start)(void);} backend = {can_start};\n'
           + ('static bool radio_phy_tx96_held(uint32_t p) { (void)p; return false; }\n'
              if 'radio_transmit_nxdn96_state(' in radio else '') +
           'static radio_tx_check_t tx_check(const codeplug_channel_t *c, bool valid) {\n'
           '  return valid && !codeplug_channel_rx_only(c) ? RADIO_TX_OK : RADIO_TX_RX_ONLY;\n}\n'
           '#define taskENTER_CRITICAL() ((void)0)\n#define taskEXIT_CRITICAL() ((void)0)\n'
           + (part(radio, variables, '/* The machine\'s questions */') if variables in radio else '')
           + part(radio, admit if admit in radio else 'static bool fsm_can_transmit', 'static bool fsm_on_dmr_channel')
           + part(radio, 'void radio_transmit(bool on)', '// The machine\'s result as the API\'s')
           + ('' if token_api or 'void radio_transmit_nxdn96(' in radio else
              'static void radio_transmit_nxdn96(const codeplug_channel_t *c) { (void)c; radio_transmit(true); }\n')
           + ('#define ASK(c, press) ((void)radio_transmit_nxdn96(c, press))\n' if token_api else
              '#define ASK(c, press) ((void)(press), radio_transmit_nxdn96(c))\n')
           + r'''
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "admission line %d: %s\n", __LINE__, #x); return 1; }} while (0)
int main(void)
{
    codeplug_channel_t c = {.mode=CODEPLUG_MODE_NXDN, .rx_freq=43000000, .tx_freq=43000000,
                            .tx_colour=1, .not_in_codeplug_flag=0x0d};
    rs.has_channel = rs.has_requested = rs.nxdn_running = true;
    rs.tx[RFSM_TX_KIND_VOICE] = rs.tx[RFSM_TX_KIND_DATA] = rs.tx[RFSM_TX_KIND_BEACON] = &backend;
    rs.channel = rs.requested = c;
    radio_transmit(true);
    CHECK(!fsm_can_transmit(RFSM_TX_KIND_VOICE, 0)); // generic/cable/VOX PTT never inherits the wide TX arm
    ASK(&c, 1);
    CHECK(fsm_can_transmit(RFSM_TX_KIND_VOICE, 0));
    CHECK(!fsm_can_transmit(RFSM_TX_KIND_DATA, 0) && !fsm_can_transmit(RFSM_TX_KIND_BEACON, 0));
    ptt = false;
    CHECK(!fsm_can_transmit(RFSM_TX_KIND_VOICE, 0));
    ptt = true;
    rs.is_scanning = true;
    CHECK(!fsm_can_transmit(RFSM_TX_KIND_VOICE, 0));
    rs.is_scanning = false;
    rs.dual_watch = true;
    CHECK(!fsm_can_transmit(RFSM_TX_KIND_VOICE, 0));
    rs.dual_watch = false;
    rs.requested.tx_colour = 2;
    CHECK(!fsm_can_transmit(RFSM_TX_KIND_VOICE, 0));
    rs.requested = c;
    rs.channel.rx_freq = rs.channel.tx_freq = c.tx_freq + 100;
    CHECK(!fsm_can_transmit(RFSM_TX_KIND_VOICE, 0));
    rs.channel = c;
    rs.channel.not_in_codeplug_flag = 1; // not even NXDN48 may send on an NXDN96 screen request
    CHECK(!fsm_can_transmit(RFSM_TX_KIND_VOICE, 0));
    radio_transmit(true);
    CHECK(fsm_can_transmit(RFSM_TX_KIND_VOICE, 0)); // ordinary NXDN48 transmit unchanged
    rs.channel = c;
    radio_transmit_plain();
    CHECK(!fsm_can_transmit(RFSM_TX_KIND_VOICE, 0));
    {
        codeplug_channel_t memory = c;
        memory.not_in_codeplug_flag = CODEPLUG_RAM_NXDN96 | CODEPLUG_RAM_NXDN96_TX;
        memory.not_in_codeplug_channel = 10;
        rs.requested = rs.channel = memory;
        ptt = 17;
        ASK(&memory, 17);
        CHECK(fsm_can_transmit(RFSM_TX_KIND_VOICE, 0)); // an explicitly enabled memory may send here
        rs.requested.not_in_codeplug_channel = 11;
        CHECK(!fsm_can_transmit(RFSM_TX_KIND_VOICE, 0)); // a different memory with otherwise identical RF cannot
        rs.requested = rs.channel = c;
        CHECK(!fsm_can_transmit(RFSM_TX_KIND_VOICE, 0)); // nor the coincident VFO
    }
    ptt = 3;
    ASK(&c, 3);
    radio_transmit(false);
    CHECK(!fsm_can_transmit(RFSM_TX_KIND_VOICE, 0));
    ASK(&c, 3); // the same already-consumed press cannot queue another call
    CHECK(!fsm_can_transmit(RFSM_TX_KIND_VOICE, 0));
    ptt = 5;
    ASK(&c, 3); // a stale UI event must not borrow the next physical press
    CHECK(!fsm_can_transmit(RFSM_TX_KIND_VOICE, 0));
    ASK(&c, 5);
    CHECK(fsm_can_transmit(RFSM_TX_KIND_VOICE, 0));
    ptt = 7; // release/repress before the radio task takes press 5; the UI missed the edge
    CHECK(!fsm_can_transmit(RFSM_TX_KIND_VOICE, 0));
    puts("PASS: NXDN96 admission matches the opted-in memory or VFO, frequency, RAN and physical PTT.");
    return 0;
}
''')
    cc = [a.cc, 'cc'] if a.zig else [a.cc]
    if a.zig and os.name == 'nt':
        cc += ['-target', 'x86_64-windows-gnu']
    with TemporaryDirectory(dir=HERE, prefix='nx96-admission-') as tmp:
        d = Path(tmp)
        (d / 'admission.c').write_text(src, encoding='utf-8')
        out = d / ('admission.exe' if os.name == 'nt' else 'admission')
        subprocess.run([*cc, '-O2', '-Wall', '-Wextra', '-Werror', '-I', str(service), str(d / 'admission.c'),
                        '-o', str(out)], check=True)
        return subprocess.run([str(out)], cwd=d, timeout=5).returncode


if __name__ == '__main__':
    raise SystemExit(main())
