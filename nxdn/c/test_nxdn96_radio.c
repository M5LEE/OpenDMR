/* Host-only checks of the actual NXDN frame-to-speaker and transmit gates. */
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "codeplug.h"
#include "nxdn_core.h"
#include "nxdn_radio.h"
#include "afrx.h"

typedef uint32_t TickType_t;
static unsigned heard_voice, speaker_starts, ptt_requests;
static TickType_t ticks = 500;
static TickType_t xTaskGetTickCount(void) { return ticks; }
static void vocoderReset(void) {}
void voice_play_prepare(void) { speaker_starts++; }
void voice_play_end(void) {}
static void p25_ev_log(uint16_t event, uint16_t arg) { (void)event; (void)arg; }
static void voice(const uint8_t frame[9]) { (void)frame; heard_voice++; }
static void call_publish(void) {}

volatile nxdn_radio_stats_t nxdn_radio_stats;
static nxdn_rx rx;
static nxdn_sacch_super super;
static nxdn_call_t call;
static struct { bool active; } published;
static bool ignored;
static uint32_t nxdn_play_frames, rx_voice_logged;
static uint8_t tx_ran = 1;
static uint16_t tx_src = 257;
static volatile TickType_t last_voice, heard_at;
static volatile bool heard;
static const voice_play_cfg_t play_cfg;

#ifdef CODEPLUG_RAM_NXDN96_TX
#define MODEM_MOD_SCALE_ONE 1024u
static void transmit96(void) { assert(!"this host test never transmits"); }
#define FACTORY_CAL_FROM_DEFAULT 2
typedef struct { bool valid; unsigned source; } factory_cal_t;
static factory_cal_t test_cal = {true, 0};
static bool manual_ptt, lo_locked = true;
static uint16_t tx_bias = 0x4343;
static bool input_nxdn96_ptt_valid(uint32_t press) { return manual_ptt && press == 1; }
static bool factory_cal_nxdn96_tx_supported(uint32_t freq, uint8_t max_bias)
{
    (void)freq;
    return test_cal.valid && test_cal.source != FACTORY_CAL_FROM_DEFAULT && (tx_bias & 255u) != 0 &&
           (tx_bias & 255u) <= max_bias;
}
static uint16_t factory_cal_mod_bias(uint32_t freq) { (void)freq; return tx_bias; }
static bool trx_locked(void) { return lo_locked; }
static bool active, tx_active; // the recorder sets active for the entire receive lifetime; exercise real PHY queries
#define taskENTER_CRITICAL() ((void)0)
#define taskEXIT_CRITICAL() ((void)0)
#endif

#define AFREC_BW_FLAT 0x0F
#define OVERLAY_AMBE 1
static const afrx_ops_t *active_ops;
bool afrx_start(const afrx_ops_t *ops)
{
    if (active_ops) {
        return active_ops == ops;
    }
    active_ops = ops;
#ifdef CODEPLUG_RAM_NXDN96_TX
    active = true;
#endif
    active_ops->rx_init();
    return true;
}
bool afrx_running(const afrx_ops_t *ops) { return active_ops == ops; }
void afrx_stop(void)
{
    active_ops = NULL;
#ifdef CODEPLUG_RAM_NXDN96_TX
    active = false;
#endif
}
void afrx_ptt(bool on) { ptt_requests += on; }
bool afrx_transmitting(void) { return false; }
static void samples(int16_t *x, int n) { nxdn_rx_samples(&rx, x, n); }
#ifdef BENCH_REAL_POLL
static uint32_t nxdn_play_address, play_index;
static TickType_t play_next;
static void flash_read(uint32_t address, void *dst, uint32_t bytes)
{
    (void)address;
    (void)dst;
    (void)bytes;
    assert(!"this host test never reads playback from flash");
}
#else
static void poll(void) {}
#endif
static void end_call(void);
static void transmit(void) { assert(!"this host test never transmits"); }

// The transport loop is also taken from afrx.c. Stub out its hardware clock and the modem's AF buffer only.
#define CLOCK_HALVES 32
#define pdMS_TO_TICKS(n) (n)
static TickType_t last_half;
static uint32_t clk_samples, clk_n, clk_off[CLOCK_HALVES], next_half_us, afrec_half_us;
static int16_t half[256];
static bool running = true, half_available;
static uint32_t systime_get_us(void) { return ticks * 1000; }
static int afrec_read(int16_t *out, bool *end)
{
    if (!half_available) {
        return 0;
    }
    half_available = false;
    memset(out, 0, sizeof(half));
    *end = true;
    afrec_half_us = systime_get_us();
    return 256;
}

/* Function bodies and ops tables below are extracted unchanged from nxdn_radio.c. */
#include "nxdn96_radio_test.inc"

static unsigned failures;
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); failures++; } } while (0)

static void start_wide(void)
{
#ifdef BENCH_BOUND_RX
    CHECK(nxdn_radio_start(true, tx_ran, tx_src));
#elif defined(BENCH_HAVE_NX96)
    CHECK(nxdn_radio_start(true));
#else
    nxdn_radio_start();
#endif
    CHECK(active_ops != NULL);
}

static void start_narrow(void)
{
#ifdef BENCH_BOUND_RX
    CHECK(nxdn_radio_start(false, 0, 0));
#elif defined(BENCH_HAVE_NX96)
    CHECK(nxdn_radio_start(false));
#else
    nxdn_radio_start();
#endif
    CHECK(active_ops != NULL);
}

static void init_counts(void)
{
    nxdn_radio_stop();
    memset(&call, 0, sizeof(call));
    memset(&super, 0, sizeof(super));
    tx_ran = 1;
    tx_src = 257;
    ticks = 500;
    heard_voice = speaker_starts = ptt_requests = 0;
}

static nxdn_frame_t traffic(void)
{
    return (nxdn_frame_t){.lich = 0x56, .lich_ok = true,
                          .sacch_ok = true, .sacch_sr = 0xC1, .halves = 3};
}

static void header(uint8_t message_type, uint8_t option, uint8_t cipher, uint8_t type, uint16_t dst)
{
    nxdn_frame_t f = {.lich = 0x40, .lich_ok = true, .sacch_ok = true,
                      .sacch_sr = 1, .facch_ok = 1};
    f.facch[0][0] = message_type;
    f.facch[0][2] = (uint8_t)((type << 5) | option);
    f.facch[0][4] = 5;
    f.facch[0][5] = (uint8_t)(dst >> 8);
    f.facch[0][6] = (uint8_t)dst;
    f.facch[0][7] = (uint8_t)(cipher << 6);
    rx.cb(rx.ctx, &f);
}

static void test_vfo_tx_interlock(void)
{
    /* Model both VFO slots without requiring a new byte in the saved record. */
    _Static_assert(offsetof(codeplug_channel_t, not_in_codeplug_flag) == 56, "disk record changed");
    codeplug_channel_t c = {.mode = CODEPLUG_MODE_NXDN, .not_in_codeplug_flag = 0x01};
    CHECK(!codeplug_channel_rx_only(&c));
    c.not_in_codeplug_flag = 0x05;
    CHECK(codeplug_channel_rx_only(&c));
    c.not_in_codeplug_flag = 0x07;
    CHECK(codeplug_channel_rx_only(&c));
#ifdef BENCH_HAVE_NX96
    codeplug_set_vfo_nxdn96(&c, false);
    CHECK(c.not_in_codeplug_flag == 0x03 && !codeplug_channel_rx_only(&c));
    codeplug_set_vfo_nxdn96(&c, true);
    CHECK(c.not_in_codeplug_flag == 0x07);
#endif
    c.mode = CODEPLUG_MODE_DMR;
    CHECK(!codeplug_channel_rx_only(&c));
    c.mode = CODEPLUG_MODE_NXDN;
    c.not_in_codeplug_flag = 0x04;
    CHECK(codeplug_channel_rx_only(&c)); // wide saved memory without transmit permission
    c.not_in_codeplug_flag = 0;
    c.flag4 = CODEPLUG_FLAG4_RX_ONLY;
    CHECK(codeplug_channel_rx_only(&c));

    init_counts();
    start_wide();
    CHECK(active_ops->transmit == NULL);
    CHECK(active_ops->data == NULL);
    nxdn_radio_transmit(true);
    nxdn_radio_transmit(false);
    CHECK(ptt_requests == 0);
    nxdn_radio_stop();
    start_narrow();
    CHECK(active_ops->transmit == transmit);
    nxdn_radio_transmit(true);
    nxdn_radio_transmit(false);
    CHECK(ptt_requests == 1);
}

static void test_manual_wide_tx_gate(void)
{
    const uint32_t freq = 43850000; // synthetic 10 Hz units, not used for RF
    codeplug_channel_t c = {.mode = CODEPLUG_MODE_NXDN, .not_in_codeplug_flag = 0x05,
                            .rx_freq = freq, .tx_freq = freq};
    CHECK(codeplug_channel_rx_only(&c)); // selecting 12.5K by itself never arms TX
#ifdef BENCH_HAVE_NX96_TX
    CHECK(codeplug_set_vfo_nxdn96_tx(&c, true));
#endif
    CHECK(!codeplug_channel_rx_only(&c)); // NXDN96 TX must be separately enabled on a simplex RAM VFO
    c.tx_freq++;
    CHECK(codeplug_channel_rx_only(&c));
    c.tx_freq--;
    c.flag4 = CODEPLUG_FLAG4_RX_ONLY;
    CHECK(codeplug_channel_rx_only(&c));
    c.flag4 = 0;
    codeplug_set_vfo_nxdn96(&c, false);
    codeplug_set_vfo_nxdn96(&c, true);
    CHECK(codeplug_channel_rx_only(&c)); // leaving and reentering wide mode does not revive the arm
    init_counts();
#ifdef BENCH_HAVE_NX96_TX
    manual_ptt = false;
    CHECK(nxdn_radio_start(true, tx_ran, tx_src));
    CHECK(nxdn_radio_start96_tx(tx_ran, tx_src, freq) == false); // refuse a silent RX-to-TX upgrade in place
    nxdn_radio_stop();
    CHECK(nxdn_radio_start96_tx(tx_ran, tx_src, freq));
    CHECK(active_ops && active_ops->transmit == transmit96 && active_ops->data == NULL);
    nxdn_radio_transmit(true);
    CHECK(ptt_requests == 0); // no virtual PTT
    manual_ptt = true;
    CHECK(!nxdn_radio_arm96(1)); // no valid destination programmed yet
    nxdn_radio_set_target(tx_ran, tx_src, 1, false);
    test_cal.valid = false;
    CHECK(!nxdn_radio_arm96(1));
    test_cal.valid = true;
    test_cal.source = FACTORY_CAL_FROM_DEFAULT;
    CHECK(!nxdn_radio_arm96(1));
    test_cal.source = 0;
    lo_locked = false;
    CHECK(!nxdn_radio_arm96(1));
    lo_locked = true;
    tx_bias = 0xEEEE;
    CHECK(!nxdn_radio_arm96(1)); // needs more than the allowed reduction
    tx_bias = 0;
    CHECK(!nxdn_radio_arm96(1));
    tx_bias = 0x4343;
    CHECK(p25_phy_active()); // our own AF recorder is active before the PTT is admitted
    tx_active = true;
    CHECK(!nxdn_radio_arm96(1));
    tx_active = false;
    CHECK(nxdn_radio_arm96(1));
    nxdn_radio_transmit(true);
    nxdn_radio_transmit(false);
    CHECK(ptt_requests == 1);
    nxdn_radio_transmit(true);
    CHECK(ptt_requests == 1); // no automatic restart using an old authorization
    nxdn_radio_stop();
    manual_ptt = false;
#else
    (void)freq;
#endif
}

static void test_clear_ehr_only(void)
{
    init_counts();
    start_wide();
    nxdn_frame_t f = traffic();
    rx.cb(rx.ctx, &f);
    CHECK(heard_voice == 0 && speaker_starts == 0);

    header(NXDN_MSG_VCALL, 3, 0, NXDN_CALL_GROUP, 1); // EFR
    rx.cb(rx.ctx, &f);
    CHECK(heard_voice == 0 && speaker_starts == 0);
    header(NXDN_MSG_VCALL, 2, 1, NXDN_CALL_GROUP, 1); // scrambled EHR
    rx.cb(rx.ctx, &f);
    CHECK(heard_voice == 0 && speaker_starts == 0);
    header(NXDN_MSG_VCALL, 2, 0, NXDN_CALL_INDIVIDUAL, tx_src + 1);
    rx.cb(rx.ctx, &f);
    CHECK(heard_voice == 0);
    header(NXDN_MSG_VCALL, 2, 0, NXDN_CALL_GROUP, 1);
    rx.cb(rx.ctx, &f);
    CHECK(heard_voice == 4 && call.active && call.src == 5 && call.ran == 1);

    f.sacch_sr = 0xC2; // different RAN
    rx.cb(rx.ctx, &f);
    CHECK(heard_voice == 4 && !call.active);
    f = traffic();
    rx.cb(rx.ctx, &f);
    CHECK(heard_voice == 4);
    header(NXDN_MSG_VCALL, 2, 0, NXDN_CALL_INDIVIDUAL, tx_src);
    rx.cb(rx.ctx, &f);
    CHECK(heard_voice == 8 && call.active && call.dst == tx_src);
    header(0x03, 0, 0, NXDN_CALL_GROUP, 1); // VCALL_IV, encrypted
    rx.cb(rx.ctx, &f);
    CHECK(heard_voice == 8 && !call.active);

    header(NXDN_MSG_VCALL, 2, 0, NXDN_CALL_GROUP, 1);
    f.lich = 0x36; // trunked traffic, not this test path
    rx.cb(rx.ctx, &f);
    CHECK(heard_voice == 8);
    header(NXDN_MSG_TX_REL, 0, 0, NXDN_CALL_GROUP, 1);
    f = traffic();
    rx.cb(rx.ctx, &f);
    CHECK(heard_voice == 8 && !call.active);

    header(NXDN_MSG_VCALL, 2, 0, NXDN_CALL_GROUP, 1);
    // If FEC fails on a half stolen for control traffic, the lower-level decoder might flag it as voice.
    f.lich = 0x52; // FACCH1 in first half; only second half can be speech
    f.halves = 3;
    rx.cb(rx.ctx, &f);
    CHECK(heard_voice == 10);
    f.lich = 0x58; // EHR alternate FACCH1 idle frame: no speech at all
    rx.cb(rx.ctx, &f);
    CHECK(heard_voice == 10);
    nxdn_radio_stop();
}

static void test_narrow_still_plays(void)
{
    init_counts();
    start_narrow();
    nxdn_frame_t f = traffic();
    rx.cb(rx.ctx, &f); // legacy late entry still opens on valid SACCH
    CHECK(heard_voice == 4 && speaker_starts == 1);
    nxdn_radio_stop();
}

static void test_idle_facch_is_not_a_release(void)
{
    init_counts();
    start_wide();
    header(NXDN_MSG_VCALL, 2, 0, NXDN_CALL_GROUP, 1);
    CHECK(call.active);
    nxdn_frame_t f = {
        .lich = 0x58, .lich_ok = true, .sacch_ok = true,
        .sacch_sr = 0x81, .facch_ok = 1, .facch = {{NXDN_MSG_TX_REL}},
    };
    rx.cb(rx.ctx, &f);
    CHECK(call.active); // on the idle frame, even a CRC collision is not a valid message
    f.lich = 0x50; // the same decoded message in an actual FACCH1 frame
    rx.cb(rx.ctx, &f);
    CHECK(!call.active);
    nxdn_radio_stop();
}

static void sacch_part(unsigned part, uint8_t ran)
{
    const uint8_t vcall[9] = {NXDN_MSG_VCALL, 0, (NXDN_CALL_GROUP << 5) | 2, 0, 5, 0, 9, 0, 0};
    nxdn_frame_t f = {
        .lich = (part & 1u) ? 0x58 : 0x56, .lich_ok = true, .sacch_ok = true,
        .sacch_sr = (uint8_t)(((3 - part) << 6) | ran),
    };
    for (unsigned i = part * 18; i < (part + 1) * 18; i++) {
        f.sacch_data = (f.sacch_data << 1) | ((vcall[i / 8] >> (7 - (i % 8))) & 1u);
    }
    rx.cb(rx.ctx, &f);
}

static void test_late_entry_is_one_ran_in_order(void)
{
    init_counts();
    tx_ran = 0;
    start_wide();
    for (unsigned i = 0; i < 4; i++) {
        sacch_part(i, (i < 2) ? 1 : 2);
    }
    CHECK(!call.active && speaker_starts == 0);
    sacch_part(0, 2);
    sacch_part(2, 2);
    sacch_part(1, 2);
    sacch_part(3, 2);
    CHECK(!call.active && speaker_starts == 0);

    for (unsigned i = 0; i < 4; i++) {
        sacch_part(i, 2);
    }
    CHECK(call.active && call.ran == 2 && call.src == 5 && call.dst == 9);
    CHECK(speaker_starts == 1);
    nxdn_radio_stop();
}

static void test_bad_sacch_cannot_extend_previous_call(void)
{
    const uint8_t stop_types[] = {NXDN_MSG_TX_REL, 0x03, NXDN_MSG_VCALL};
    for (unsigned k = 0; k < sizeof(stop_types); k++) {
        init_counts();
        start_wide();
        header(NXDN_MSG_VCALL, 2, 0, NXDN_CALL_GROUP, 1);
        nxdn_frame_t f = traffic();
        rx.cb(rx.ctx, &f);
        CHECK(call.active && heard_voice == 4);
        f = (nxdn_frame_t){.lich = 0x40, .lich_ok = true, .sacch_ok = false, .facch_ok = 1};
        f.facch[0][0] = stop_types[k];
        f.facch[0][2] = (NXDN_CALL_GROUP << 5) | 3; // EFR if interpreted as a VCALL
        rx.cb(rx.ctx, &f);
        CHECK(!call.active);
        f = traffic();
        rx.cb(rx.ctx, &f);
        CHECK(heard_voice == 4 && !call.active);
        nxdn_radio_stop();
    }
}

static nxdn_frame_t repeat_control(void)
{
    const uint8_t fcl[] = {NXDN_MSG_VCALL, 0, (NXDN_CALL_GROUP << 5) | 2, 0, 5, 0, 1, 0, 0, 0};
    // Handset trace: NXDN96 superframe with both copies of the current VCALL, but no usable SACCH.
    nxdn_frame_t f = {.lich = 0x50, .lich_ok = true, .facch_ok = 3};
    memcpy(f.facch[0], fcl, sizeof(fcl));
    memcpy(f.facch[1], fcl, sizeof(fcl));
    return f;
}

static void test_repeat_control_does_not_cut_up_speech(void)
{
    init_counts();
    start_wide();
    header(NXDN_MSG_VCALL, 2, 0, NXDN_CALL_GROUP, 1);
    nxdn_frame_t f = traffic();
    nxdn_frame_t control = repeat_control();
    for (unsigned i = 0; i < 4; i++) {
        ticks += 40;
        rx.cb(rx.ctx, &f);
        CHECK(call.active && super.got == 1);
        const TickType_t last = last_voice;
        ticks += 40;
        rx.cb(rx.ctx, &control);
        CHECK(call.active && call.src == 5 && call.dst == 1 && call.ran == 1);
        CHECK(speaker_starts == 1 && heard_voice == 4 * (i + 1));
        CHECK(super.got == 0 && last_voice == last);
    }
    header(NXDN_MSG_TX_REL, 2, 0, NXDN_CALL_GROUP, 1);
    CHECK(!call.active);
    nxdn_radio_stop();
}

#ifdef BENCH_REAL_POLL
static void test_repeated_control_cannot_hold_a_silent_call(void)
{
    init_counts();
    start_wide();
    header(NXDN_MSG_VCALL, 2, 0, NXDN_CALL_GROUP, 1);
    nxdn_frame_t speech = traffic();
    rx.cb(rx.ctx, &speech);
    CHECK(call.active && heard_voice == 4 && speaker_starts == 1);
    const TickType_t last = ticks;
    nxdn_frame_t control = repeat_control();
    for (TickType_t t = 40; t < pdMS_TO_TICKS(CALL_TIMEOUT); t += 40) {
        ticks = last + t;
        rx.cb(rx.ctx, &control);
        active_ops->poll();
        CHECK(call.active && heard_voice == 4 && speaker_starts == 1);
    }
    ticks = last + pdMS_TO_TICKS(CALL_TIMEOUT);
    rx.cb(rx.ctx, &control);
    active_ops->poll();
    CHECK(!call.active);
    rx.cb(rx.ctx, &control);
    rx.cb(rx.ctx, &speech);
    CHECK(!call.active && heard_voice == 4 && speaker_starts == 1);
    nxdn_radio_stop();
}
#endif

static void test_unverified_control_cannot_authorize_voice(void)
{
    nxdn_frame_t f = traffic();
    init_counts();
    start_wide();
    nxdn_frame_t control = repeat_control();
    rx.cb(rx.ctx, &control);
    rx.cb(rx.ctx, &f);
    CHECK(!call.active && heard_voice == 0 && speaker_starts == 0);
    nxdn_radio_stop();

    enum { ONE_COPY, DIFFERENT_COPIES, DIFFERENT_CALLER, DIFFERENT_DEST,
           OTHER_TYPE, RELEASE, IV, CIPHER, EFR, NEW_HEADER, WRONG_RAN, MIXED, IDLE, BAD_LICH, CASES };
    for (unsigned i = 0; i < CASES; i++) {
        init_counts();
        start_wide();
        header(NXDN_MSG_VCALL, 2, 0, NXDN_CALL_GROUP, 1);
        rx.cb(rx.ctx, &f);
        CHECK(call.active && heard_voice == 4);
        control = repeat_control();
        switch (i) {
            case ONE_COPY: control.facch_ok = 1; break;
            case DIFFERENT_COPIES: control.facch[1][1] = 1; break;
            case DIFFERENT_CALLER: control.facch[0][4] = control.facch[1][4] = 6; break;
            case DIFFERENT_DEST: control.facch[0][6] = control.facch[1][6] = 2; break;
            case OTHER_TYPE: control.facch[0][2] = control.facch[1][2] = 2; break;
            case RELEASE: control.facch[1][0] = NXDN_MSG_TX_REL; break;
            case IV: control.facch[1][0] = 0x03; break;
            case CIPHER: control.facch[0][7] = control.facch[1][7] = 0x40; break;
            case EFR: control.facch[0][2] |= 1; control.facch[1][2] |= 1; break;
            case NEW_HEADER: control.lich = 0x40; break;
            case WRONG_RAN: control.sacch_ok = true; control.sacch_sr = 2; break;
            case MIXED: control.lich = 0x52; control.halves = 2; break;
            case IDLE: control.lich = 0x58; break;
            case BAD_LICH: control.lich_ok = false; break;
        }
        rx.cb(rx.ctx, &control);
        rx.cb(rx.ctx, &f);
        CHECK(!call.active && heard_voice == 4 && speaker_starts == 1);
        nxdn_radio_stop();
    }
}

static void test_missing_sync_revokes_call_and_fragments(void)
{
    init_counts();
    start_wide();
    header(NXDN_MSG_VCALL, 2, 0, NXDN_CALL_GROUP, 1);
    sacch_part(0, 1);
    CHECK(call.active && super.got == 1);
    // A 32 ms AF capture half plus a second half covers the expected frame and its FSW.
    rx.state = 1; // the previous call left the demodulator tracking
    rx.t0 = 0;
    int16_t silence[256] = {0};
    active_ops->samples(silence, 256);
    active_ops->samples(silence, 256);
    CHECK(rx.misses == 1);
    CHECK(!call.active && super.got == 0);
    for (unsigned part = 1; part < 4; part++) {
        sacch_part(part, 1);
    }
    nxdn_frame_t f = traffic();
    rx.cb(rx.ctx, &f);
    CHECK(!call.active && heard_voice == 0);
    nxdn_radio_stop();
}

static void test_new_header_without_vcall_revokes_old_call(void)
{
    init_counts();
    start_wide();
    header(NXDN_MSG_VCALL, 2, 0, NXDN_CALL_GROUP, 1);
    CHECK(call.active);
    nxdn_frame_t f = {.lich = 0x40, .lich_ok = true, .sacch_ok = true, .sacch_sr = 1};
    rx.cb(rx.ctx, &f);
    CHECK(!call.active);
    f = traffic();
    rx.cb(rx.ctx, &f);
    CHECK(!call.active && heard_voice == 0);
    nxdn_radio_stop();
}

static void test_receiver_keeps_ran_and_id_of_tuned_path(void)
{
    init_counts();
    start_wide(); // RAN 1 and unit 257 when this VFO is tuned
    tx_ran = 2; // a UI target update for the other Dual Watch path must not change the active RX filter
    tx_src = 258;
    header(NXDN_MSG_VCALL, 2, 0, NXDN_CALL_INDIVIDUAL, 257);
    nxdn_frame_t f = traffic();
    rx.cb(rx.ctx, &f);
    CHECK(call.active && call.ran == 1 && call.dst == 257 && heard_voice == 4);
    nxdn_radio_stop();
}

static void test_capture_gap_revokes_call(void)
{
    init_counts();
    start_wide();
    header(NXDN_MSG_VCALL, 2, 0, NXDN_CALL_GROUP, 1);
    sacch_part(0, 1);
    CHECK(call.active && super.got == 1);

    last_half = ticks - 32; // a normal 32 ms interval is not a call boundary
    half_available = true;
    capture_pass(active_ops);
    CHECK(call.active && super.got == 1);

    ticks += 160; // four missing capture halves: the next samples may still be aligned to a 40 ms air frame
    half_available = true;
    capture_pass(active_ops);
    CHECK(!call.active && super.got == 0);
    nxdn_frame_t f = traffic();
    rx.cb(rx.ctx, &f);
    CHECK(heard_voice == 0);
    nxdn_radio_stop();
}

static void test_valid_new_header_always_breaks_old_call(void)
{
    init_counts();
    start_wide();
    header(NXDN_MSG_VCALL, 2, 0, NXDN_CALL_GROUP, 1);
    nxdn_frame_t f = traffic();
    rx.cb(rx.ctx, &f);
    CHECK(speaker_starts == 1 && heard_voice == 4);
    header(NXDN_MSG_VCALL, 2, 0, NXDN_CALL_GROUP, 1); // same source, destination and RAN after a missed release
    CHECK(speaker_starts == 2 && call.active);
    nxdn_radio_stop();
}

static void test_recording(const char *path, bool continuity)
{
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL);
    if (!f) {
        return;
    }
    init_counts();
    tx_ran = continuity ? 1 : 0; // the private test tap uses RAN 1; the public reference uses RAN 0
    start_wide();
    uint8_t raw[512];
    size_t n;
    while ((n = fread(raw, 1, sizeof(raw), f)) > 0) {
        CHECK(n % 2 == 0);
        int16_t pcm[256];
        for (size_t k = 0; k < n / 2; k++) {
            pcm[k] = (int16_t)((unsigned)raw[2 * k] | ((unsigned)raw[2 * k + 1] << 8));
        }
        active_ops->samples(pcm, (int)(n / 2));
    }
    CHECK(ferror(f) == 0);
    fclose(f);
    if (continuity) {
        // A short contiguous handset tap ends at the repeat FACCH1, before TX release.
        CHECK(heard_voice == 4 && speaker_starts == 1 && call.active);
    } else {
        CHECK(heard_voice == 716 && speaker_starts == 1 && !call.active);
    }
    printf("NXDN96 capture through the handset frame handler: %u voice frames queued, %u calls started, active=%d.\n",
           heard_voice, speaker_starts, call.active);
    nxdn_radio_stop();
}

int main(int argc, char **argv)
{
    if (argc > 3 || (argc == 3 && strcmp(argv[1], "--continuity96") != 0)) {
        return 2;
    }
    test_vfo_tx_interlock();
    test_manual_wide_tx_gate();
    test_clear_ehr_only();
    test_narrow_still_plays();
    test_idle_facch_is_not_a_release();
    test_late_entry_is_one_ran_in_order();
    test_bad_sacch_cannot_extend_previous_call();
    test_repeat_control_does_not_cut_up_speech();
#ifdef BENCH_REAL_POLL
    test_repeated_control_cannot_hold_a_silent_call();
#endif
    test_unverified_control_cannot_authorize_voice();
    test_missing_sync_revokes_call_and_fragments();
    test_new_header_without_vcall_revokes_old_call();
    test_receiver_keeps_ran_and_id_of_tuned_path();
    test_capture_gap_revokes_call();
    test_valid_new_header_always_breaks_old_call();
    if (argc > 1) {
        test_recording(argv[argc - 1], argc == 3);
    }
    if (failures) {
        fprintf(stderr, "%u handset checks failed\n", failures);
        return 1;
    }
    puts("PASS: temporary VFO and manual PTT interlocks, clear EHR receive, RAN, private-call and release gates.");
    return 0;
}
