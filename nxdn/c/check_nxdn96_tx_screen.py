"""Run the bench TX screen and request lifecycle offline with synthetic RF status."""
import argparse
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent


def part(text, start, end):
    i = text.index(start)
    return text[i:text.index(end, i + len(start))]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('--cc', default='gcc')
    p.add_argument('--zig', action='store_true')
    a = p.parse_args()
    src = a.source.resolve() / 'src'
    ui = (src / 'ui' / 'ui.h').read_text(encoding='utf-8')
    app = (src / 'app' / 'tx_screen.c').read_text(encoding='utf-8')
    radio = (src / 'services' / 'radio.c').read_text(encoding='utf-8')
    driver = (src / 'services' / 'radio_rf.c').read_text(encoding='utf-8')
    header = (src / 'services' / 'radio.h').read_text(encoding='utf-8')
    tx96_status = 'radio_tx96_state_t' in header
    test = r'''
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "radio.h"
#include "radio_fsm.h"
#define taskENTER_CRITICAL() ((void)0)
#define taskEXIT_CRITICAL() ((void)0)
#define BEEP_DMR_TX_START 1
#define SOUND_PROMPT_SILENT 0
#define SETTINGS_BIT_PTT_LATCH 1
#define BEEP_POLL_MS 10
#define TOT_BEEP_S 5
#define LATCH_END_MS 3000
#define TOT_UNIT_S 15
#define SOUND_DMR_TX_START 1
#define SOUND_ERROR 2
#define SOUND_TX_TIMEOUT 3
#define SOUND_KEY 4
static struct { uint8_t length; struct { uint32_t first_digit_delay; } durations; } sequence;
static struct { unsigned beep_options, audio_prompt_mode, bitfield_options, tx_timeout_beep_x5_secs; } settings;
typedef int tx_target_t;
static uint32_t now, press = 1, popped, sounds, timer;
static bool pa, released, ptt_line_down = true;
static struct { codeplug_channel_t channel, requested; bool has_channel, has_requested, has_new_channel,
    is_scanning, dual_watch, nxdn_running, dmr_running, tx_without_tones, ptt_down;
    const struct test_backend *tx[RFSM_TX_KINDS]; } rs;
static struct test_backend {
    bool (*can_start)(void);
    void (*start)(void);
    void (*stop)(void);
    bool (*sending)(void);
    void (*finished)(void);
} backend;
static const struct test_backend *tx_on;
static rfsm_t fsm;
static bool beacon_done, sending;
static unsigned starts, tails, finishes;
static void p25_ev_log(uint16_t e, uint16_t a) { (void)e; (void)a; }
static void radio_wake(void) {}
void radio_monitor(const codeplug_channel_t *c) { (void)c; }
static bool input_nxdn96_ptt_valid(uint32_t p) { return (p & 1u) && p == press && ptt_line_down; }
static void sound_play(unsigned value) { sounds = value; }
static bool sound_is_playing(void) { return false; }
static uint32_t systime_get_ms(void) { return now; }
static void ui_timer_start(uint32_t t) { timer = t; }
static void ui_timer_stop(void) { timer = 0; }
static void ui_pop(void) { popped++; }
static void ui_key_beep(const void *p) { (void)p; }
static bool dmr_repeater_failed(void) { return false; }
static void aprs_after_ptt(void) {}
'''
    test += part(ui, '// Keys: the keypad', '// The channel of a screen')
    test += r'''
static void post_signal(void) {}
static bool handle_sequence(const ui_event_t *ev) { (void)ev; return false; }
static bool signal_keys(const ui_event_t *ev) { (void)ev; return false; }
static void end_signal(void) {}
'''
    test += part(app, 'typedef enum {\n    TX_REFUSED', 'static const ui_screen_t tx_screen;')
    test += part(radio, '// The NXDN96 PTT screen', '/* The machine\'s questions */')
    if tx96_status:
        if 'static uint32_t tx96_owner;' in radio:
            test += 'static uint32_t tx96_owner;\n'
        test += r'''
#define NX96_WATCH_MS 50u
static uint32_t irq_save(void) { return 0; }
static void irq_restore(uint32_t p) { (void)p; }
static uint32_t rf96_press = 1;
static bool rf96_is_keyed(void) { return pa; }
#define rf96_released released
static bool nx96_allowed = true;
static bool nxdn_radio_arm96(uint32_t p) { return nx96_allowed && input_nxdn96_ptt_valid(p); }
static radio_tx_check_t tx_check(const codeplug_channel_t *c, bool valid) {
    return valid && codeplug_channel_nxdn96_tx(c) ? RADIO_TX_OK : RADIO_TX_RX_ONLY;
}
static bool aprs_take_request(uint16_t *id) { (void)id; return false; }
static bool data_take_request(uint16_t *id) { (void)id; return false; }
static bool data_failed(void) { return false; }
static bool data_ended(void) { return false; }
'''
        if 'radio_phy_tx96_held(' in driver:
            test += part(driver, 'bool radio_phy_tx96_held(', 'void radio_phy_tx96_end(')
        test += part(radio, 'static void fsm_ptt_refused(', '/* The work of each tick')
        test += part(radio, 'static bool ptt96_matches(', 'static bool fsm_on_dmr_channel(')
        test += part(radio, 'static void fsm_tx_begin(', 'static void fsm_apply_channel(')
        test += part(radio, 'static void fsm_pass(', '/* The task.')
        test += r'''
static bool backend_can_start(void) { return true; }
static void backend_start(void) { ++starts; sending = true; pa = true; released = false; rf96_press = press; }
static void backend_stop(void) { ++tails; }
static bool backend_sending(void) { return sending; }
static void backend_finished(void) { ++finishes; }
static void work(void) {}
static const rfsm_ops_t model = {.can_transmit = fsm_can_transmit, .tx_begin = fsm_tx_begin,
    .tx_ending = fsm_tx_ending, .tx_end = fsm_tx_end, .ptt_refused = fsm_ptt_refused,
    .rx_work = work, .scan_work = work, .tx_work = work, .ending_work = work};
'''
    test += part(radio, 'void radio_transmit(bool on)', '// The machine\'s result as the API\'s')
    test += part(app, 'static uint32_t elapsed_s(', '// The DTMF pair of a code')
    test += part(app, 'static void stop(', 'static void enter(')
    test += part(app, 'static bool dmr(', '// The DTMF pair of a keypad')
    test += part(app, 'static bool latch_allowed(', 'static void end_signal(')
    test += part(app, 'static bool handle(const ui_event_t *ev)', 'static void leave(')
    test += r'''
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "NXDN96 screen line %d: %s\n", __LINE__, #x); return 1; } } while (0)
int main(void) {
    const ui_event_t tick = {.type = UI_EVENT_TIMER};
    const ui_event_t side_up = {.type = UI_EVENT_KEY_RELEASE, .key = UI_KEY_SK1};
    tx.channel = (codeplug_channel_t){.mode = CODEPLUG_MODE_NXDN, .rx_freq = 43000000, .tx_freq = 43000000,
                                       .not_in_codeplug_flag = 0x0d};
    tx.ptt_press = 1;
    tx.state = TX_STARTING;
    start();
    CHECK(!popped && !sounds && timer && rs.ptt_down);
    now = 5;
    (void)handle(&tick); // accepting the request does not yet imply a PA edge
    CHECK(!popped && !sounds);
'''
    if tx96_status:
        test += '    CHECK(tx.state == TX_NX96_WAIT && radio_transmit_nxdn96_state(1) == RADIO_TX96_QUEUED);\n'
    test += r'''
    pa = true;
    now = 32;
    (void)handle(&tick);
    CHECK(tx.state == TX_ON && !popped);
    (void)handle(&side_up); // unverified UI input must not cancel a still-confirmed chord
    CHECK(!popped);
    // The sampled PTT token stays down; the RF path has detected SK1 release and ended the call.
    released = true;
    pa = false;
    now = 15001;
    (void)handle(&tick); // deliberately missed the key-up UI event
    CHECK(popped == 1 && timer == 0 && !sounds && !rs.ptt_down);
'''
    if tx96_status:
        test += r'''
    tx.ptt_press = press = 3;
    tx.state = TX_STARTING;
    now += 50;
    start();
    CHECK(radio_transmit_nxdn96_state(3) == RADIO_TX96_QUEUED);
    CHECK(radio_transmit_nxdn96_state(1) == RADIO_TX96_DONE);
    rs.channel = rs.requested = tx.channel;
    rs.has_channel = rs.has_requested = rs.nxdn_running = true;
    backend = (struct test_backend){backend_can_start, backend_start, backend_stop, backend_sending, backend_finished};
    rs.tx[RFSM_TX_KIND_VOICE] = &backend;
    rfsm_init(&fsm, &model);
    nx96_allowed = false;
    fsm_pass();
    CHECK(radio_transmit_nxdn96_state(3) == RADIO_TX96_DONE);
    (void)handle(&tick);
    CHECK(popped == 2 && !sounds && !rs.ptt_down);
    nx96_allowed = true;
    fsm_pass();
    CHECK(!starts && !tails && !finishes && fsm.state == RFSM_RX);

    // A brief raw PTT release can reach the radio task without changing the input task's generation.
    const uint32_t original_press = press = 5;
    const unsigned before_glitch = starts;
    CHECK(radio_transmit_nxdn96(&tx.channel, original_press));
    fsm_pass();
    CHECK(starts == before_glitch + 1 && radio_transmit_nxdn96_state(original_press) == RADIO_TX96_ON);
    ptt_line_down = false; // the live line went up; do not deliver a new UI event or generation
    fsm_pass();
    CHECK(fsm.state == RFSM_TX_ENDING);
    ptt_line_down = true;
    fsm_pass();
    CHECK(starts == before_glitch + 1);
    pa = sending = false;
    fsm_pass(); // TX_DONE can drain a pending PTT before a second fsm_pass()
    CHECK(starts == before_glitch + 1);
    CHECK(fsm.state == RFSM_RX && radio_transmit_nxdn96_state(original_press) == RADIO_TX96_DONE);
    fsm_pass();
    CHECK(starts == before_glitch + 1);

    // First a normal release observed by the radio task, then a release/repress between its passes.
    for (unsigned lost_edge = 0; lost_edge < 2; lost_edge++) {
        const uint32_t a = 7 + 4 * lost_edge, b = a + 2;
        const unsigned first_start = starts;
        const unsigned first_tail = tails;
        const unsigned first_finish = finishes;
        press = a;
        CHECK(radio_transmit_nxdn96(&tx.channel, a));
        fsm_pass();
        CHECK(starts == first_start + 1 && radio_transmit_nxdn96_state(a) == RADIO_TX96_ON);
        if (!lost_edge) {
            press = 0;
            radio_transmit(false);
            fsm_pass();
            CHECK(fsm.state == RFSM_TX_ENDING);
        }
        press = b;
        CHECK(radio_transmit_nxdn96(&tx.channel, b));
        fsm_pass();
        CHECK(starts == first_start + 1 && radio_transmit_nxdn96_state(b) == RADIO_TX96_QUEUED);
        pa = sending = false;
        fsm_pass();
        CHECK(radio_transmit_nxdn96_state(b) != RADIO_TX96_DONE); // A's completion cannot finish B
        CHECK(starts == first_start + 2 && radio_transmit_nxdn96_state(b) == RADIO_TX96_ON);
        CHECK(tails == first_tail + 1 && finishes == first_finish + 1);
        press = 0;
        radio_transmit(false);
        pa = sending = false;
        fsm_pass();
        CHECK(fsm.state == RFSM_RX && radio_transmit_nxdn96_state(b) == RADIO_TX96_DONE);
    }
'''
    test += '\n    puts("NXDN96 screen: queued, on-air and completed states track the exact press.");\n    return 0;\n}\n'
    cc = [a.cc, 'cc'] if a.zig else [a.cc]
    if a.zig and os.name == 'nt':
        cc += ['-target', 'x86_64-windows-gnu']
    with TemporaryDirectory(dir=HERE, prefix='nx96-txscreen-') as tmp:
        d = Path(tmp)
        f = d / 'screen.c'
        f.write_text(test, encoding='utf-8')
        out = d / ('screen.exe' if os.name == 'nt' else 'screen')
        subprocess.run([*cc, '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-Wno-unused-variable',
                        '-I', str(src / 'services'), str(f), str(src / 'services' / 'radio_fsm.c'), '-o', str(out)], check=True)
        return subprocess.run([str(out)], timeout=5).returncode


if __name__ == '__main__':
    raise SystemExit(main())
