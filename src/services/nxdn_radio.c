/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
 * following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
 *    disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
 *    following disclaimer in the documentation and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote
 *    products derived from this software without specific prior written permission.
 *
 * 4. Use of this source code or binary releases for commercial purposes is strictly forbidden without the written
 *    permission of the copyright holder. This includes, without limitation, incorporation in a commercial product or
 *    incorporation into a product or project which allows commercial use.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * OpenDMR, service: NXDN48 and experimental clear NXDN96 EHR receive (nxdn_radio.h).
 *
 * The modem records its AF input (the FD6818's discriminator, the DMR settings kept) in two halves of 256 samples;
 * the task reads each half as the modem finishes it (every 32 ms) into nxdn_core.c, which finds the frames and decodes
 * them. Voice frames (VCH, AMBE+2 in DMR's bit order) go through our vocoder into the playback's queue of 20 ms frames
 * (voice_play.c: into the prompt FIFO, the path the beeps take, which plays while the modem stays in FM).
 * The caller and the group come from the SACCH superframe (VCALL) or a FACCH1; a TX_REL or no voice for CALL_TIMEOUT
 * ends the call. The demodulator's state and the voice queue live in the vocoder's overlay RAM after its own.
 *
 * Transmit (transmit(), the PTT): the recording stopped, the mic's 20 ms frames through our AMBE+2 encoder, 4 a frame
 * (nxdn_core.c: a lead, the preamble, a first frame with the VCALL, voice frames, a last with the TX_REL), each NXDN48
 * symbol sent twice through the P25 physical layer's transmit FIFO (4800 symbols/s), the modem's 4FSK level scaled
 * down to NXDN48's deviation meanwhile (modem_set_mod_scale()); then the recording again.
 */

#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "hw.h"
#include "leds.h"
#include "modem.h"
#include "systime.h"
#include "vocoder.h"
#include "radio.h"
#include "radio_hooks.h"
#include "p25_phy.h"
#include "p25_radio.h"
#include "nxdn_core.h"
#include "nxdn_radio.h"
#include "ui.h"
#include "last_heard.h"
#include "flash.h"
#include "dmr_compat.h"
#include "voice_play.h"
#include "afrx.h"
#include "factory_cal.h"
#include "input.h"
#include "trx.h"

#define PCM_FRAMES     16   // 320 ms of decoded voice
#define PLAY_START     4    // frames queued before the playback starts: they come 4 at a time every 80 ms (an NXDN
#define PLAY_START_MS  10   // frame, decoded once its last quarter, 16 ms, is read): one frame's, kept this long
#define CALL_TIMEOUT   320  // ms without a voice frame: the call ended (a frame is 80 ms)
#define TAP_SAMPLES    2048 // the last samples as recorded, for tools over the cable (256 ms)
#define VCH_LOG        256  // the last voice frames received, for tools over the cable (5 s)
#define TX_LEAD_MAX    240  // symbols of lead at most (100 ms)

#define OVERLAY_BSS __attribute__((section(".nxdn_bss"))) // after the vocoder's RAM (ckcpu.ld), not zeroed

volatile nxdn_radio_stats_t nxdn_radio_stats;

static nxdn_rx rx OVERLAY_BSS;
static nxdn_sacch_super super OVERLAY_BSS;
static int16_t pcm[PCM_FRAMES][VOICE_PLAY_SAMPLES] OVERLAY_BSS; // the playback's queue
int16_t nxdn_tap[TAP_SAMPLES] OVERLAY_BSS; // the recording, nxdn_tap_n samples in so far (ring)
volatile uint32_t nxdn_tap_n;
volatile uint32_t nxdn_tap_hold; // not 0 (over the cable): the tap kept as it is, to be read out whole
// what the tap keeps (over the cable): 0 the recording, 1 the vocoder's output, 2 the samples into the FIFO
volatile uint32_t nxdn_tap_source;

static void tap_put(const int16_t *x, int n)
{
    if (nxdn_tap_hold) {
        return;
    }
    for (int i = 0; i < n; i++) {
        nxdn_tap[(nxdn_tap_n + (uint32_t)i) % TAP_SAMPLES] = x[i];
    }
    nxdn_tap_n += (uint32_t)n;
}
// A test of the vocoder and the playback without the air (over the cable, nxdn/py/flash_play.py): AMBE frames (9
// bytes each) in the flash window from nxdn_play_address, nxdn_play_frames of them played 4 every 80 ms as a call
// would bring them, around and around until nxdn_play_frames is 0 again; the received voice ignored meanwhile
volatile uint32_t nxdn_play_address, nxdn_play_frames;
static uint32_t play_index;
static TickType_t play_next;
uint8_t nxdn_vch_log[VCH_LOG][9] OVERLAY_BSS; // the voice frames as received (ring, nxdn_vch_log_n so far), for
volatile uint32_t nxdn_vch_log_n;              // nxdn/py/vch_check.py against the frames sent

/* transmit: the PTT (nxdn_radio_transmit()), where to (nxdn_radio_set_target()), settings and counters over the cable */
static volatile uint16_t tx_src, tx_dst = 1;
static volatile uint8_t tx_ran = 1;
static volatile bool tx_individual;
static nxdn_tx tx OVERLAY_BSS;
static uint8_t tx_ambe[4][9] OVERLAY_BSS;
static uint8_t tx_syms[TX_LEAD_MAX + NXDN_PREAMBLE_SYMS + NXDN_FRAME_SYMS] OVERLAY_BSS;
static uint8_t tx_dibits[2 * NXDN_FRAME_SYMS] OVERLAY_BSS;
// the deviation: the modem's 4FSK level (+3 = 1944 Hz, as DMR; nxdn/README.md) times this / 1024: NXDN48's 1050 Hz
volatile uint32_t nxdn_tx_dev = 553;
volatile uint32_t nxdn_tx_lead = 144;   // symbols (+3, -3 ...) before the preamble: the first voice frame's time
volatile uint32_t nxdn_tx_low_power;    // not 0: 50 mW (tests with the radios side by side)
volatile uint32_t nxdn_tx_source;       // 0 the mic; 1 the AMBE frames of the flash test (nxdn_play_address)
volatile uint32_t nxdn_tx_stats[4];     // calls, frames, encoder frames, underruns (the last call's)

static bool receive96;
static volatile bool tx96_pending; // a single physical PTT request, cleared on finish/fault as well as release
static bool tx96_armed;
static uint32_t tx96_frequency, tx96_press;
static uint32_t tx96_mod_scale;
static uint16_t tx96_dst;
static bool tx96_individual;
static bool in_superframe96;
static uint8_t rx_ran96;
static uint16_t rx_id96;
static nxdn_call_t call;
static bool ignored; // the call on the air is not for us (another unit called, another RAN)
static TickType_t last_voice;
static volatile TickType_t heard_at;
static volatile bool heard;
static const afrx_ops_t ops96_tx;


/* ---- the call ---- */

static struct {
    bool active;
    uint16_t src;
    uint32_t tg_or_pc;
} published;

uint32_t nxdn_call_tg_or_pc(const nxdn_call_t *c)
{
    return (c->type == 4) ? (((uint32_t)LAST_HEARD_PC_FLAG << 24) | c->dst) : c->dst;
}

static void call_publish(void)
{
    uint32_t tg_or_pc = nxdn_call_tg_or_pc(&call);

    if ((call.active == published.active) && (call.src == published.src) && (tg_or_pc == published.tg_or_pc)) {
        return;
    }
    if (call.active && (call.src != 0) && ((call.src != published.src) || (tg_or_pc != published.tg_or_pc))) {
        last_heard_add(call.src, tg_or_pc, LAST_HEARD_TS_NXDN, NULL); // its own IDs: not in the DMR IDs
    }
    published.active = call.active;
    published.src = call.src;
    published.tg_or_pc = tg_or_pc;

    ui_event_t ev = {.type = UI_EVENT_DATA, .what = UI_DATA_SIGNAL};

    ui_post(&ev);
}

static uint32_t rx_voice_logged; // voice frames of the call in the delay log (p25_radio.c)

static void call_begin(void)
{
    if (!call.active) {
        if (receive96) {
            voice_play_cut(); // a previous call's tail must not be heard as part of this call
        }
        rx_voice_logged = 0;
        memset(&call, 0, sizeof(call));
        call.active = true;
        call.rate9600 = receive96;
        last_voice = xTaskGetTickCount(); // the timeout from now: a VCALL comes a frame before the voice (else poll()
                                          // ended the call at once with the last call's time, 2026-11-20)
        vocoderReset();
        voice_play_prepare(); // the speaker on while the voice comes (the VCALL frame is before it)
        p25_ev_log(44, 0);    // the delay log (p25_radio.c): a call begins
        nxdn_radio_stats.calls++;
    }
}

static void call_end(void)
{
    call.active = false;
    in_superframe96 = false;
    voice_play_end(); // what is queued played out, then the speaker off
    memset(&super, 0, sizeof(super));
    call_publish();
}

// a VCALL or TX_REL (SACCH superframe or FACCH1): who and to whom
static void message(const uint8_t *msg, int len, uint8_t ran)
{
    uint8_t type;
    uint16_t src, dst;

    if (!nxdn_msg_call(msg, len, &type, &src, &dst)) {
        return;
    }
    if ((msg[0] & 0x3F) == NXDN_MSG_TX_REL) {
        if (call.active) {
            call_end();
        }
        return;
    }
    if ((type == NXDN_CALL_INDIVIDUAL) && (dst != tx_src)) { // a unit called, not us
        if (call.active) { // begun on its SACCH (on_frame()) before its VCALL was read
            call_end();
        }
        ignored = true;
        return;
    }
    call_begin();
    call.type = type;
    call.src = src;
    call.dst = dst;
    call.ran = ran;
}

/* ---- the voice ---- */

static void voice(const uint8_t ambe[9])
{
    int16_t *out = voice_play_frame();
    if (!out) { // the playback fell behind: the newest frame dropped
        nxdn_radio_stats.pcm_drops++;
        return;
    }
    memcpy(nxdn_vch_log[nxdn_vch_log_n % VCH_LOG], ambe, 9);
    nxdn_vch_log_n++;
    uint32_t t0 = systime_get_us();
    vocoderDecodeFrame(ambe, out);
    uint32_t took = systime_get_us() - t0;
    if (nxdn_tap_source == 1) {
        tap_put(out, VOICE_PLAY_SAMPLES);
    }
    nxdn_radio_stats.dec_us_sum += took;
    if (took > nxdn_radio_stats.dec_us_max) {
        nxdn_radio_stats.dec_us_max = took;
    }
    voice_play_put();
    nxdn_radio_stats.vch++;
}

static void sync_gap96(void *ctx)
{
    (void)ctx;
    heard = false;
    if (call.active) {
        call_end();
    } else {
        super.got = 0;
    }
}

// Check all copies before applying any of them. A verified release, IV or unsupported VCALL wins.
static bool stop96(const uint8_t *msg)
{
    uint8_t kind = msg[0] & 0x3F;
    if ((kind == NXDN_MSG_TX_REL) || (kind == 0x03)) { // VCALL_IV
        return true;
    }
    if (kind != NXDN_MSG_VCALL) {
        return false;
    }
    uint8_t type = msg[2] >> 5;
    uint16_t dst = (uint16_t)((msg[5] << 8) | msg[6]);
    return ((msg[2] & 7) != 2) || ((msg[7] >> 6) != 0) ||
           ((type != 0) && (type != NXDN_CALL_GROUP) && (type != NXDN_CALL_INDIVIDUAL)) ||
           ((type == NXDN_CALL_INDIVIDUAL) && (dst != rx_id96));
}

static void vcall96(const uint8_t *msg, uint8_t ran)
{
    if ((msg[0] & 0x3F) == NXDN_MSG_VCALL) {
        uint16_t src = (uint16_t)((msg[3] << 8) | msg[4]);
        uint16_t dst = (uint16_t)((msg[5] << 8) | msg[6]);
        uint8_t type = msg[2] >> 5;
        if (call.active && ((call.src != src) || (call.dst != dst) || (call.type != type) || (call.ran != ran))) {
            call_end();
        }
        call_begin();
        call.type = type;
        call.src = src;
        call.dst = dst;
        call.ran = ran;
    }
}

static bool repeat_control96(const nxdn_frame_t *f, uint8_t facch_halves)
{
    const uint8_t *msg = f->facch[0];
    return call.active && in_superframe96 && (facch_halves == 3) && ((msg[0] & 0x3F) == NXDN_MSG_VCALL) &&
           (memcmp(msg, f->facch[1], sizeof(f->facch[0])) == 0) && ((msg[2] >> 5) == call.type) &&
           (((msg[3] << 8) | msg[4]) == call.src) && (((msg[5] << 8) | msg[6]) == call.dst);
}

static void on_frame96(const nxdn_frame_t *f)
{
    if (!f->lich_ok) {
        nxdn_radio_stats.lich_bad++;
        sync_gap96(NULL);
        return;
    }
    uint8_t func = NXDN_LICH_FUNC(f->lich);
    if ((NXDN_LICH_RF(f->lich) != 2) || (func == 1)) {
        sync_gap96(NULL);
        return; // not conventional voice traffic
    }
    // A stolen half is never voice and the idle frame's payload is undefined (TS 1-B 4.1.2.1).
    uint8_t voice_halves = nxdn_lich_voice_halves(f->lich);
    uint8_t facch_halves = (func == 3) ? 0 : (f->facch_ok & (3u ^ voice_halves));
    uint8_t ran = f->sacch_sr & 0x3F;
    if (f->sacch_ok) {
        nxdn_radio_stats.sacch_ok++;
        if ((rx_ran96 != 0) && (ran != rx_ran96)) {
            nxdn_radio_stats.other_ran++;
            sync_gap96(NULL);
            return;
        }
        if (call.active && (ran != call.ran)) {
            sync_gap96(NULL);
        }
    }

    uint8_t msg[9];
    bool have_sacch_msg = nxdn_sacch_add_rate(&super, f, msg, true);
    bool stop = have_sacch_msg && stop96(msg);
    bool have_facch_vcall = false;
    for (int h = 0; h < 2; h++) {
        if (facch_halves & (1u << h)) {
            nxdn_radio_stats.facch_ok++;
            stop |= stop96(f->facch[h]);
            have_facch_vcall |= (f->facch[h][0] & 0x3F) == NXDN_MSG_VCALL;
        }
    }
    if (!stop && !f->sacch_ok && (func == 2) && repeat_control96(f, facch_halves)) {
        // A duplicate clear VCALL on a control-only frame can preserve an already verified call. It cannot
        // start one, supply a RAN, carry voice or refresh the voice timeout. sacch_add_rate discarded its fragment.
        return;
    }
    if (stop || !f->sacch_ok || ((func == 0) && !have_facch_vcall)) {
        // A release is authoritative even with damaged SACCH. Without a verified RAN a VCALL may not start speech.
        // A new non-superframe header without a verified VCALL cannot inherit the previous call, either.
        sync_gap96(NULL);
        return;
    }
    if ((func == 0) && in_superframe96) {
        call_end(); // a new header after traffic, even when its IDs equal those of the previous call
    }
    heard = true;
    heard_at = xTaskGetTickCount();
    if (have_sacch_msg) {
        vcall96(msg, ran);
    }
    for (int h = 0; h < 2; h++) {
        if (facch_halves & (1u << h)) {
            vcall96(f->facch[h], ran);
        }
    }
    uint8_t halves = f->halves & voice_halves;
    if (call.active && (func != 0)) {
        in_superframe96 = true;
    }
    if (call.active && (func == 2) && halves) {
        last_voice = heard_at;
        for (int k = 0; k < 4; k++) {
            if (halves & (1u << (k / 2))) {
                voice(f->vch[k]);
            }
        }
    }
    call_publish();
}

static void on_frame(void *ctx, const nxdn_frame_t *f)
{
    (void)ctx;
    nxdn_radio_stats.frames++;
    if (receive96) {
        on_frame96(f);
        return;
    }
    if (!f->lich_ok) {
        nxdn_radio_stats.lich_bad++;
        // If we are coasting in an active call and voice halves are extracted, allow processing
        if (!call.active || !f->halves) {
            return;
        }
    }
    heard = true;
    heard_at = xTaskGetTickCount();
    if (f->sacch_ok) {
        nxdn_radio_stats.sacch_ok++;
        // another RAN than the channel's (0: any): not ours, nothing of it taken
        uint8_t ran = (uint8_t)(f->sacch_sr & 0x3F);
        if ((tx_ran != 0) && (ran != tx_ran)) {
            nxdn_radio_stats.other_ran++;
            if (!call.active) {
                ignored = true;
            }
            return;
        }
    }
    if (ignored && !call.active) { // a call not for us: its frames ignored until a VCALL for us comes
        uint8_t msg[9];
        for (int h = 0; h < 2; h++) {
            if (f->facch_ok & (1u << h)) {
                ignored = false; // judged again from this one
                message(f->facch[h], 10, (uint8_t)(f->sacch_sr & 0x3F));
            }
        }
        if (nxdn_sacch_add(&super, f, msg)) {
            ignored = false;
            message(msg, 9, (uint8_t)(f->sacch_sr & 0x3F));
        }
        return;
    }
    // a frame whose SACCH holds, of our RAN (above): the call begins now (the speaker starting, voice_play.c), not only
    // once its VCALL is read (the first frame's FACCH1s, missed now and then: a frame, 80 ms, later otherwise). An
    // individual call to another unit is told by the VCALL: ignored from then on (message())
    if (!call.active && f->sacch_ok && !nxdn_play_frames) {
        call_begin();
    }
    uint8_t msg[9];
    if (nxdn_sacch_add(&super, f, msg)) {
        message(msg, 9, (uint8_t)(f->sacch_sr & 0x3F));
    }
    for (int h = 0; h < 2; h++) {
        if (f->facch_ok & (1u << h)) {
            nxdn_radio_stats.facch_ok++;
            message(f->facch[h], 10, (uint8_t)(f->sacch_sr & 0x3F));
        }
    }
    // a call begins with a frame whose SACCH or FACCH1 CRC holds (LICH parity alone: 1 in 2 by chance), noise
    // decoded as voice otherwise
    if (f->halves && !ignored && (call.active || f->sacch_ok || f->facch_ok) && !nxdn_play_frames) {
        call_begin();
        last_voice = xTaskGetTickCount();
        if (rx_voice_logged < 3) {
            p25_ev_log(45, (uint16_t)rx_voice_logged++); // a voice frame received, before its decoding
        }
        for (int k = 0; k < 4; k++) {
            if (f->halves & (1u << (k / 2))) {
                voice(f->vch[k]);
            }
        }
    }
    call_publish();
}

/* ---- the playback (voice_play.c) ---- */

// the samples into the FIFO (the tap: nxdn_tap_source 2)
static void play_tap(const int16_t *x, int n)
{
    if (nxdn_tap_source == 2) {
        tap_put(x, n);
    }
}

static const voice_play_cfg_t play_cfg = {
    .frames = pcm,
    .count = PCM_FRAMES,
    .start = PLAY_START,
    .start_ms = PLAY_START_MS,
    .underruns = &nxdn_radio_stats.underruns,
    .writes = &nxdn_radio_stats.feed_writes,
    .tap = play_tap,
};

static const voice_play_cfg_t play_cfg96 = {
    .frames = pcm,
    .count = PCM_FRAMES,
    .start = PLAY_START,
    .start_ms = PLAY_START_MS,
    .finish_short = true,
    .underruns = &nxdn_radio_stats.underruns,
    .writes = &nxdn_radio_stats.feed_writes,
    .tap = play_tap,
};

/* ---- transmit ---- */

// NXDN48 symbols (dibits) into the physical layer's FIFO, each twice (it sends 4800 a second)
static void put(const uint8_t *syms, int n)
{
    while (n > 0) {
        int k = (n > NXDN_FRAME_SYMS) ? NXDN_FRAME_SYMS : n;
        for (int i = 0; i < k; i++) {
            tx_dibits[2 * i] = tx_dibits[2 * i + 1] = syms[i];
        }
        p25_phy_tx_put(tx_dibits, 2 * k);
        syms += k;
        n -= k;
    }
}

/* A transmission while the PTT stays held (afrx.c: the call ended, the playback and the recording off): the lead, the preamble and
   the first frame into the FIFO and the transmitter keyed (the first voice frame comes 4 mic frames and their
   encoding later, ~95 ms: the lead and the first frame cover that, the interrupt taking a block 30 ms ahead); then a
   frame for every 4 mic frames. The PTT released: the frame finished with silence, the last frame (TX_REL); once
   sent, back to receive. */
static void transmit(void)
{
    vocoderReset();
    afrx_fifo_prepare(nxdn_tx_dev);
    nxdn_tx_stats[0]++;

    uint32_t lead = (nxdn_tx_lead > TX_LEAD_MAX) ? TX_LEAD_MAX : nxdn_tx_lead;
    for (uint32_t i = 0; i < lead; i++) {
        tx_syms[i] = (i & 1) ? 3 : 1; // +3, -3
    }
    int n = (int)lead + nxdn_tx_begin(&tx, tx_src, tx_dst, tx_ran,
                                      tx_individual ? NXDN_CALL_INDIVIDUAL : NXDN_CALL_GROUP, &tx_syms[lead]);
    put(tx_syms, n);
    bool started = afrx_fifo_key(nxdn_tx_low_power != 0);
    int16_t pcm[160];
    int halves = 0, nf = 0;
    uint32_t play = 0, voice_frames_logged = 0;
    bool ending = false;
    while (started) {
        if (!afrx_ptt_held()) {
            ending = true;
        }
        if (ending && (nf == 0)) {
            break;
        }
        bool frame = false;
        if (ending) {
            memset(pcm, 0, sizeof(pcm)); // silence to the end of the frame of 4
            frame = true;
        } else if (sound_mic_take(&pcm[80 * halves])) {
            if (++halves == 2) {
                halves = 0;
                frame = true;
            }
        }
        if (!frame) {
            vTaskDelay(pdMS_TO_TICKS(2));
            continue;
        }
        if ((nxdn_tx_source == 1) && nxdn_play_frames && !ending) {
            if (play >= nxdn_play_frames) {
                play = 0;
            }
            flash_read(nxdn_play_address + (9 * play++), tx_ambe[nf], 9);
        } else {
            vocoderEncodeFrame(pcm, tx_ambe[nf]);
        }
        nxdn_tx_stats[2]++;
        if (++nf < 4) {
            continue;
        }
        nf = 0;
        put(tx_syms, nxdn_tx_voice(&tx, (const uint8_t(*)[9])tx_ambe, tx_syms));
        nxdn_tx_stats[1]++;
        if (voice_frames_logged < 3) {
            p25_ev_log(36, (uint16_t)voice_frames_logged++); // the delay log (p25_radio.c): a voice frame into the FIFO
        }
    }
    if (started) {
        put(tx_syms, nxdn_tx_end(&tx, tx_syms));
    }
    uint32_t underruns = afrx_fifo_finish(started);
    if (started) {
        nxdn_tx_stats[3] = underruns;
    }
}

/* ---- NXDN96 bench transmit ---- */

// At 4800 symbols/s, 120 ms of training lets the 80 ms AMBE group reach the FIFO before the modem's 30 ms lookahead.
#define TX96_LEAD_SYMS     576
#define TX96_DEV_SCALE     ((MODEM_MOD_SCALE_ONE * 2400u + 1944u / 2u) / 1944u) // nominal, not an RF measurement
#define TX96_MIC_WAIT_MS   100u
#define TX96_BLOCK_WAIT_MS 95u // the running modem asks for a new block every 30 ms
#define TX96_DRAIN_MS      240u // FIFO deadline; the two modem halves below can take another 60 ms

// End even if the modem stops asking for data. After the FIFO empties, account for both modem RAM halves.
static void drain96(void)
{
    p25_phy_tx_pad();
    TickType_t start = xTaskGetTickCount();
    while (radio_phy_tx96_active() && (p25_phy_tx_level() != 0) &&
           (xTaskGetTickCount() - start < pdMS_TO_TICKS(TX96_DRAIN_MS))) {
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    start = xTaskGetTickCount();
    while (radio_phy_tx96_active() && (p25_phy_tx_level() == 0) && (xTaskGetTickCount() - start < pdMS_TO_TICKS(60))) {
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

static void transmit96(void)
{
    const uint32_t press = tx96_press;
    if (!tx96_pending || !afrx_ptt_held() || !input_nxdn96_ptt_valid(press) || p25_phy_active()) {
        goto done;
    }
    vocoderReset();
    afrx_fifo_prepare(tx96_mod_scale);
    // The physical FIFO already sends one dibit per symbol. Do not use NXDN48's duplicating put().
    for (int i = 0; i < NXDN_FRAME_SYMS; ++i) {
        tx_syms[i] = (i & 2) ? 3 : 1;
    }
    for (int i = 0; i < TX96_LEAD_SYMS / NXDN_FRAME_SYMS; ++i) {
        p25_phy_tx_put(tx_syms, NXDN_FRAME_SYMS);
    }
    int n = nxdn_tx_begin96(&tx, rx_id96, tx96_dst, rx_ran96,
                            tx96_individual ? NXDN_CALL_INDIVIDUAL : NXDN_CALL_GROUP, tx_syms);
    p25_phy_tx_put(tx_syms, n);
    bool keyed = input_nxdn96_ptt_valid(press) && afrx_ptt_held() && (p25_phy_tx_begin96(press, tx96_frequency) == 0);
    if (keyed) {
        int16_t mic[160];
        unsigned halves = 0, frames = 0;
        bool ending = false, fault = false;
        TickType_t start = xTaskGetTickCount();
        TickType_t last_mic = start;
        TickType_t last_block = start;
        uint32_t blocks = p25_phy_tx_blocks;
        nxdn_tx_stats[0]++;
        for (;;) {
            TickType_t now = xTaskGetTickCount();
            uint32_t sent = p25_phy_tx_blocks;
            if (sent != blocks) {
                blocks = sent;
                last_block = now;
            }
            if (p25_phy_tx_underrun != 0 || !radio_phy_tx96_active() ||
                (now - last_block >= pdMS_TO_TICKS(TX96_BLOCK_WAIT_MS))) {
                fault = true;
                break;
            }
            ending |= !afrx_ptt_held() || !input_nxdn96_ptt_valid(press) || radio_phy_tx96_press_released();
            if (ending) {
                if (!frames && !halves) {
                    break;
                }
                memset(&mic[80 * halves], 0, (2 - halves) * 80 * sizeof(mic[0]));
            } else if (sound_mic_take(&mic[80 * halves])) {
                last_mic = now;
                if (++halves < 2) {
                    continue;
                }
            } else {
                if (now - last_mic >= pdMS_TO_TICKS(TX96_MIC_WAIT_MS)) {
                    fault = true;
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(2));
                continue;
            }
            halves = 0;
            vocoderEncodeFrame(mic, tx_ambe[frames++]);
            nxdn_tx_stats[2]++;
            if (frames == 4) {
                if (!radio_phy_tx96_active() || p25_phy_tx_underrun || p25_phy_tx_room() < 2 * NXDN_FRAME_SYMS) {
                    fault = true;
                    break;
                }
                n = nxdn_tx_voice96(&tx, (const uint8_t (*)[9])tx_ambe, tx_syms);
                p25_phy_tx_put(tx_syms, n);
                nxdn_tx_stats[1] += 2;
                frames = 0;
            }
        }
        nxdn_tx_stats[3] = p25_phy_tx_underrun; // exclude idle blocks after TX_REL
        if (!fault && radio_phy_tx96_active() && p25_phy_tx_room() >= NXDN_FRAME_SYMS + P25_PHY_BLOCK_BYTES * 4 &&
            !p25_phy_tx_underrun) {
            n = nxdn_tx_end96(&tx, tx_syms);
            p25_phy_tx_put(tx_syms, n);
            drain96();
        }
        p25_phy_tx_end();
    }
    (void)afrx_fifo_finish(false); // this path already stopped the PHY; restore mic capture and the modulation scale
done:
    afrx_ptt(false);
    tx96_pending = false;
}

void nxdn_radio_set_target(uint8_t ran, uint16_t src, uint16_t dst, bool individual)
{
    taskENTER_CRITICAL();
    tx_ran = ran & 0x3F;
    tx_src = src;
    tx_dst = dst;
    tx_individual = individual;
    taskEXIT_CRITICAL();
}

static uint32_t nxdn96_mod_scale(uint32_t frequency)
{
    if (!factory_cal_nxdn96_tx_supported(frequency, 254u)) {
        return 0;
    }
    // Preserve the genuine calibration. Limit the requested gain before the byte would clip.
    const uint32_t bias = factory_cal_mod_bias(frequency) & 0xffu;
    const uint32_t limit = (256u * MODEM_MOD_SCALE_ONE - 1u) / bias;
    const uint32_t scale = (limit < TX96_DEV_SCALE) ? limit : TX96_DEV_SCALE;
    // Bench guard: do not attempt TX if it needs more than 10% reduction from the nominal gain.
    // Register headroom is not a measurement of actual deviation.
    return (scale * 10u >= TX96_DEV_SCALE * 9u) ? scale : 0;
}

bool nxdn_radio_arm96(uint32_t press)
{
    tx96_armed = false;
    // At admission our AF recorder still owns the receive PHY. afrx stops it before transmit96() checks both owners.
    if (!afrx_running(&ops96_tx) || !input_nxdn96_ptt_valid(press) || p25_phy_tx_active() || !trx_locked() ||
        !rx_id96 || rx_id96 > 65519u) {
        return false;
    }
    const uint32_t scale = nxdn96_mod_scale(tx96_frequency);
    if (!scale) {
        return false;
    }
    taskENTER_CRITICAL();
    tx96_dst = tx_dst;
    tx96_individual = tx_individual;
    tx96_press = press;
    tx96_mod_scale = scale;
    tx96_armed = (tx_ran == rx_ran96) && (tx_src == rx_id96) && (tx96_dst != 0) &&
                 (!tx96_individual || (tx96_dst <= 65519u));
    taskEXIT_CRITICAL();
    return tx96_armed;
}

void nxdn_radio_transmit(bool on)
{
    if (!receive96) {
        afrx_ptt(on);
    } else if (!on && afrx_running(&ops96_tx)) {
        tx96_armed = false;
        afrx_ptt(false);
    } else if (on && tx96_armed && afrx_running(&ops96_tx)) {
        tx96_armed = false; // consumed by one press, even if the button went up
        if (input_nxdn96_ptt_valid(tx96_press)) {
            tx96_pending = true;
            afrx_ptt(true);
        }
    }
}

bool nxdn_radio_transmitting(void)
{
    return afrx_transmitting();
}

/* ---- receiving (afrx.c runs it) ---- */

// the receiver from scratch: starting, and after transmitting
static void rx_init(void)
{
    nxdn_rx_init_rate(&rx, on_frame, NULL, receive96);
    if (receive96) {
        rx.sync_gap = sync_gap96;
    }
    memset(&super, 0, sizeof(super));
    memset(&call, 0, sizeof(call));
    vocoderReset();
    ignored = false;
    in_superframe96 = false;
}

static void capture_gap96(void)
{
    uint32_t lost = rx.lost_sync;
    uint32_t hunts = rx.hunts;
    uint32_t false_locks = rx.false_locks;
    sync_gap96(NULL);
    rx_init(); // the old interpolation ring contains samples from before the gap
    rx.lost_sync = lost + 1;
    rx.hunts = hunts;
    rx.false_locks = false_locks;
}

static void samples(int16_t *x, int n)
{
    uint32_t t0 = systime_get_us();
    if (nxdn_tap_source == 0) {
        tap_put(x, n);
    }
    uint32_t h0 = rx.hunts, f0 = rx.false_locks, l0 = rx.lost_sync;
    nxdn_rx_samples(&rx, x, n);
    if (rx.hunts != h0) {
        p25_ev_log(46, (uint16_t)rx.ncand); // the delay log (p25_radio.c): a hunt's candidates to try
    }
    if (rx.false_locks != f0) {
        p25_ev_log(47, (uint16_t)(rx.false_locks - f0)); // none of them decoded
    }
    if (rx.lost_sync != l0) {
        p25_ev_log(48, (uint16_t)(rx.lost_sync - l0)); // the lock lost
    }
    nxdn_radio_stats.hunts = rx.hunts;
    nxdn_radio_stats.lost_sync = rx.lost_sync;
    nxdn_radio_stats.demod_us_sum += systime_get_us() - t0;
}

static void poll(void)
{
    if (!receive96 && nxdn_play_frames && ((int32_t)(xTaskGetTickCount() - play_next) >= 0)) { // the flash test
        if (!call.active) {
            call_begin();
            play_next = xTaskGetTickCount();
        }
        for (int k = 0; k < 4; k++) {
            uint8_t ambe[9];
            if (play_index >= nxdn_play_frames) {
                play_index = 0;
            }
            flash_read(nxdn_play_address + (9 * play_index++), ambe, 9);
            voice(ambe);
        }
        last_voice = xTaskGetTickCount();
        play_next += pdMS_TO_TICKS(80);
    }
    if (ignored && ((xTaskGetTickCount() - heard_at) >= pdMS_TO_TICKS(CALL_TIMEOUT))) {
        ignored = false; // the call not for us is over
    }
    if (call.active && ((xTaskGetTickCount() - last_voice) >= pdMS_TO_TICKS(CALL_TIMEOUT))) {
        call_end();
    }
}

static void end_call(void)
{
    if (call.active) {
        call_end();
    }
}

static const afrx_ops_t ops = {
    .bw = AFREC_BW_FLAT,
    .overlay = OVERLAY_AMBE,
    .play = &play_cfg,
    .rx_init = rx_init,
    .samples = samples,
    .poll = poll,
    .end_call = end_call,
    .transmit = transmit,
    .stats = {
        .halves = &nxdn_radio_stats.halves,
        .missed = &nxdn_radio_stats.missed_halves,
        .busy_us_max = &nxdn_radio_stats.busy_max_us,
    },
};

// No transmit or data callback, even if a caller outside the channel gate queues a PTT.
static const afrx_ops_t ops96 = {
    .bw = AFREC_BW_FLAT,
    .overlay = OVERLAY_AMBE,
    .play = &play_cfg96,
    .rx_init = rx_init,
    .samples = samples,
    .capture_gap = capture_gap96,
    .poll = poll,
    .end_call = end_call,
    .stats = {
        .halves = &nxdn_radio_stats.halves,
        .missed = &nxdn_radio_stats.missed_halves,
        .busy_us_max = &nxdn_radio_stats.busy_max_us,
    },
};

static const afrx_ops_t ops96_tx = {
    .bw = AFREC_BW_FLAT,
    .overlay = OVERLAY_AMBE,
    .play = &play_cfg96,
    .rx_init = rx_init,
    .samples = samples,
    .capture_gap = capture_gap96,
    .poll = poll,
    .end_call = end_call,
    .transmit = transmit96,
    .stats = {
        .halves = &nxdn_radio_stats.halves,
        .missed = &nxdn_radio_stats.missed_halves,
        .busy_us_max = &nxdn_radio_stats.busy_max_us,
    },
};

static bool nxdn_running(void)
{
    return afrx_running(&ops) || afrx_running(&ops96) || afrx_running(&ops96_tx);
}

static bool start(const afrx_ops_t *wanted, bool rate9600, uint8_t ran, uint16_t our_id, uint32_t frequency)
{
    if (nxdn_running()) {
        return afrx_running(wanted);
    }
    receive96 = rate9600;
    rx_ran96 = ran;
    rx_id96 = our_id;
    tx96_frequency = frequency;
    tx96_armed = false;
    tx96_pending = false;
    heard = false;
    memset(&published, 0, sizeof(published));
    return afrx_start(wanted);
}

bool nxdn_radio_start(bool rate9600, uint8_t ran, uint16_t our_id)
{
    return start(rate9600 ? &ops96 : &ops, rate9600, ran, our_id, 0);
}

bool nxdn_radio_start96_tx(uint8_t ran, uint16_t our_id, uint32_t frequency)
{
    return start(&ops96_tx, true, ran, our_id, frequency);
}

void nxdn_radio_stop(void)
{
    if (!nxdn_running()) {
        return;
    }
    afrx_stop();
    tx96_armed = false;
    tx96_pending = false;
    call.active = false;
    call_publish();
}

bool nxdn_radio_call(nxdn_call_t *out)
{
    *out = call;
    return call.active;
}

bool nxdn_radio_heard_within(uint32_t ms)
{
    return heard && ((xTaskGetTickCount() - heard_at) < pdMS_TO_TICKS(ms));
}
