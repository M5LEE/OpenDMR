// Use the real FIFO consumer and transmit loop. RF/mic/clock are simulated; there is no device access.
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include "nxdn_core.h"
#include "codeplug.h"
#include "p25_phy.h"
#include "input.h"
#include "uart.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL at %d: %s\n", __LINE__, #c); return false; } } while (0)
#define RAM_CODE
#define pdMS_TO_TICKS(x) (x)
#define MODEM_MOD_SCALE_ONE 1024u

typedef uint32_t TickType_t;
static volatile uint32_t fifo_in, fifo_out, p25_phy_tx_xor;
volatile uint32_t p25_phy_tx_underrun;
volatile uint32_t p25_phy_tx_blocks;
#include "tx96_fifo.inc"

static struct {
    uint32_t now, key_at, next_irq, next_mic, physical_release, repress_at, logical_release, no_irq_after;
    uint32_t scale, ended, prepared, attempted, cleaned, enc, n, encode_ms, min_space, rx_returns, cal_restores;
    uint32_t raw_release, raw_repress_at, rf_pause_at, rf_resume_at;
    uint32_t input_pause_at, cable_at, last_key_sample;
    bool keyed, low_power, key_fails, mic_fails, queued, capturing, pa_was_keyed, cable_recent;
    uint8_t symbols[100000], ambe[800][9];
} sim;
static bool tx96_pending, tx96_armed;
static uint32_t tx96_press = 1;
static uint32_t tx96_frequency, tx96_mod_scale;
static nxdn_tx tx;
static uint8_t tx_syms[444], tx_ambe[4][9];
static uint8_t rx_ran96 = 1, tx_ran, factory_bias;
static uint16_t rx_id96 = 123, tx96_dst = 4, tx_src, tx_dst;
static bool tx96_individual, tx_individual;
static unsigned ops96_tx;
static uint32_t nxdn_tx_stats[4];
static struct { codeplug_channel_t channel; } rs;
static bool rf_on_air, active, tx_active, tx_timed;
static uint16_t dmr_drive;
static uint32_t layer2, work_mode, txrx_ctrl;
volatile uint32_t p25_phy_txlog_n, p25_phy_tx_reset_us, p25_phy_tx_isr_n, p25_phy_tx_state;
#define WORK_MODE (&work_mode)
#define LAYER2_CONTROL (&layer2)
#define LAYER2_TXRX_CTRL (&txrx_ctrl)
#define WORK_MODE_PHY_CONTINUOUS 2u
#define LAYER2_PHY_SEND 0x80u
#define TXRX_PHY_SEND 0x22u
#define RF_NXDN96 0x20u
#define RF_SETUP 0x01u
#define RF_ON    0x02u
#define RF_OFF   0x04u
#define RF_RX    0x08u
#define RF_GATE  0x10u
#define PIN_PA_UHF 1u
#define PIN_PA_VHF 2u
#define UHF_FROM 40000000u
#define taskENTER_CRITICAL() ((void)0)
#define taskEXIT_CRITICAL() ((void)0)

static void record(const uint8_t b[P25_PHY_BLOCK_BYTES])
{
    assert(sim.n + TX_BLOCK_DIBITS <= sizeof(sim.symbols));
    for (unsigned i = 0; i < P25_PHY_BLOCK_BYTES; i++) {
        for (int s = 6; s >= 0; s -= 2) {
            sim.symbols[sim.n++] = (b[i] >> s) & 3;
        }
    }
}
static TickType_t xTaskGetTickCount(void) { return sim.now; }
void radio_phy_tx96_watchdog(uint32_t now);
bool radio_phy_tx96_active(void);
static bool inject_tick_after_peek, irqs_masked, timer_pending;
static void simulate_keys(void);
static uint32_t irq_save(void);
static void irq_restore(uint32_t psr);
static void timer_edge(void)
{
    timer_pending = false;
    ++sim.now;
    radio_phy_tx96_watchdog(sim.now);
}
static uint32_t systime_get_ms(void)
{
    uint32_t value = sim.now;
    if (inject_tick_after_peek) {
        inject_tick_after_peek = false;
        if (irqs_masked) {
            timer_pending = true;
        } else {
            timer_edge();
        }
    }
    return value;
}
static uint32_t systime_get_us(void) { return sim.now * 1000u; }
static void rf96_step(void);
static void vTaskDelay(TickType_t ms)
{
    while (ms--) {
        ++sim.now;
        simulate_keys();
        radio_phy_tx96_watchdog(sim.now);
        if (sim.queued && (sim.now < sim.rf_pause_at || sim.now >= sim.rf_resume_at)) {
            rf96_step();
        }
        if (sim.now == sim.next_irq && sim.capturing) {
            if (sim.now < sim.no_irq_after) {
                uint8_t b[P25_PHY_BLOCK_BYTES];
                p25_phy_tx_blocks++;
                next_block(b);
                if (sim.keyed) {
                    record(b);
                }
            }
            sim.next_irq += 30;
        }
        if (sim.keyed && p25_phy_tx_room() < sim.min_space) {
            sim.min_space = p25_phy_tx_room();
        }
    }
}
static bool sampled_level(void)
{
    return (sim.physical_release == UINT32_MAX || sim.now < sim.physical_release) ||
           (sim.repress_at != UINT32_MAX && sim.now >= sim.repress_at);
}
#define GPIO_BIT(pin) (1u << ((pin) & 31))
#define GPIO_EXT(pin) ((sim.now >= sim.raw_release && sim.now < sim.raw_repress_at) ? GPIO_BIT(pin) : 0u)
uart0_ptt_status_t uart0_ptt_status(uint32_t now, uint32_t *breaks)
{
    *breaks = 1; // one physical BREAK at onset, tested through the UART ISR in check_nxdn96_ptt.py
    return !sim.cable_recent && (sim.cable_at == UINT32_MAX || now < sim.cable_at) ? UART0_PTT_QUIET : UART0_PTT_BLOCKED;
}
bool uart0_ptt_quiet(uint32_t now, uint32_t *breaks) { return uart0_ptt_status(now, breaks) == UART0_PTT_QUIET; }
static bool cable_link_is_busy(void) { return false; }
#include "tx96_input.inc"
static void simulate_keys(void)
{
    if (sim.now - sim.last_key_sample >= 10 && (sim.input_pause_at == UINT32_MAX || sim.now < sim.input_pause_at)) {
        bool down = sampled_level();
        sample_manual_ptt(down, down != (bool)(manual_ptt_edges & 1));
        sim.last_key_sample = sim.now;
    }
}

static bool afrx_ptt_held(void) { return sim.now < sim.logical_release; }
static bool afrx_running(unsigned *ops) { return ops == &ops96_tx; }
static bool trx_locked(void) { return true; }
static bool factory_cal_nxdn96_tx_supported(uint32_t frequency, uint8_t max_bias)
{
    return frequency == tx96_frequency && factory_bias && factory_bias <= max_bias;
}
static uint16_t factory_cal_mod_bias(uint32_t frequency)
{
    assert(frequency == tx96_frequency);
    return (uint16_t)((factory_bias << 8) | factory_bias);
}
bool p25_phy_active(void) { return active || tx_active; }
bool p25_phy_tx_active(void) { return tx_active; }
static void afrx_ptt(bool on) { if (!on) { sim.logical_release = sim.now; } }
static void vocoderReset(void) {}
static void afrx_fifo_prepare(uint32_t scale)
{
    assert(!sim.keyed && !p25_phy_active());
    sim.prepared++;
    sim.scale = scale;
    fifo_in = fifo_out = p25_phy_tx_underrun = p25_phy_tx_blocks = 0;
}
static void rf_ask(uint32_t event)
{
    assert(event == RF_NXDN96);
    sim.attempted++;
    sim.queued = true;
}
static void rf_prepare(void) {}
static void rf_rx_calibration(void) { sim.cal_restores++; }
static void lna(bool on, uint32_t frequency) { assert(!on || frequency == rs.channel.rx_freq); }
static void trx_dmr_burst_tx(uint32_t frequency) { assert(frequency == rs.channel.tx_freq); }
static void trx_dmr_burst_rx(uint32_t frequency) { assert(frequency == rs.channel.rx_freq); sim.rx_returns++; }
static void leds_red(bool on) { (void)on; }
static uint16_t level_drive(uint32_t frequency, int level)
{
    assert(frequency == tx96_frequency);
    sim.low_power = level == 0;
    return sim.key_fails ? 0 : 200;
}
static void rf_pa_up(void)
{
    assert(!sim.keyed && dmr_drive > 0);
    sim.key_at = sim.now;
    sim.pa_was_keyed = rf_on_air = sim.keyed = true;
}
static uint32_t irq_save(void)
{
    bool was_masked = irqs_masked;
    irqs_masked = true;
    return was_masked;
}
static void irq_restore(uint32_t psr)
{
    irqs_masked = psr != 0;
    if (!irqs_masked && timer_pending) {
        timer_edge();
    }
}
static void gpio_output(uint32_t pin, bool level)
{
    assert(pin == (tx96_frequency >= UHF_FROM ? PIN_PA_UHF : PIN_PA_VHF));
    assert(level && irqs_masked && input_nxdn96_ptt_valid(tx96_press));
    rf_pa_up();
}
static void rf_ramp_up(void) {}
static void gpio_reset(uint32_t pin)
{
    assert(pin == PIN_PA_UHF || pin == PIN_PA_VHF);
    if (sim.keyed) {
        sim.ended = sim.now;
        sim.keyed = false;
    }
}
static void rf_off_now(void)
{
    gpio_reset(PIN_PA_UHF);
    gpio_reset(PIN_PA_VHF);
    rf_on_air = false;
    trx_dmr_burst_rx(rs.channel.rx_freq);
}
static void rf_off(void) { if (rf_on_air) { rf_off_now(); } }
static void rf_on(void) { rf_pa_up(); }
static void rf_gate(void) { assert(!"unexpected legacy burst request"); }
static bool pa_later;
static jmp_buf reset_trap;
static bool expect_reset;
static void watchdog_reset(void) __attribute__((noreturn));
static void watchdog_reset(void)
{
    assert(expect_reset && !sim.keyed && p25_phy_tx_active());
    longjmp(reset_trap, 1);
}
static void txlog(uint8_t event, uint32_t arg) { (void)event; (void)arg; }
static void radio_phy_tx(bool on, bool low_power) { (void)on; (void)low_power; assert(!"unguarded TX"); }
static void phy_soft_reset(void) { sim.capturing = false; }
static void write_half(int half, const uint8_t *block)
{
    if (half) {
        return;
    }
    assert(sim.keyed);
    sim.capturing = true;
    sim.next_irq = sim.now + 2;
    sim.next_mic = sim.now + 10;
    record(block); // first modem half
}
#include "tx96_rf.inc"
#include "tx96_rf_dispatch.inc"
#include "tx96_phy.inc"
static bool sound_mic_take(int16_t *p)
{
    if (!sim.keyed || sim.mic_fails || sim.now < sim.next_mic) {
        return false;
    }
    for (unsigned i = 0; i < 80; i++) {
        p[i] = (int16_t)sim.next_mic;
    }
    sim.next_mic += 10;
    return true;
}
static void vocoderEncodeFrame(const int16_t *p, uint8_t *a)
{
    assert(sim.enc < sizeof(sim.ambe) / sizeof(sim.ambe[0]));
    for (unsigned i = 0; i < 9; i++) {
        a[i] = (uint8_t)((i * p[0]) + p[80] + sim.enc);
    }
    memcpy(sim.ambe[sim.enc++], a, 9);
    vTaskDelay(sim.encode_ms);
}
static uint32_t afrx_fifo_finish(bool keyed)
{
    assert(!keyed && !sim.keyed);
    sim.cleaned++;
    return 0;
}
#include "tx96_radio.inc"

static void reset(void)
{
    memset(&sim, 0, sizeof(sim));
    inject_tick_after_peek = irqs_masked = timer_pending = false;
    sim.physical_release = sim.repress_at = sim.logical_release = sim.no_irq_after = UINT32_MAX;
    sim.raw_release = sim.raw_repress_at = sim.rf_pause_at = sim.rf_resume_at = UINT32_MAX;
    sim.input_pause_at = sim.cable_at = UINT32_MAX;
    manual_ptt_edges = ptt96_press = ptt96_sample_ms = ptt96_breaks = 0;
    ptt96_saw_idle = true;
    sample_manual_ptt(true, true);

    sim.encode_ms = 14;
    sim.min_space = TX_FIFO;
    tx96_pending = true;
    tx96_frequency = 43000000;
    factory_bias = 67;
    rx_id96 = 123;
    rx_ran96 = 1;
    rs.channel = (codeplug_channel_t){.mode = CODEPLUG_MODE_NXDN, .rx_freq = tx96_frequency, .tx_freq = tx96_frequency,
                                     .not_in_codeplug_flag = 0x0d};
    rf96_state = RF96_IDLE;
    rf96_guard = rf96_prepared = rf_on_air = active = tx_active = tx_timed = tx96_guarded = false;
    nxdn_radio_set_target(1, 123, 4, false);
    assert(nxdn_radio_arm96(1));
}

static bool check_vhf_scale_reaches_fifo(void)
{
    reset();
    tx96_frequency = rs.channel.rx_freq = rs.channel.tx_freq = 14530000u;
    factory_bias = 216;
    CHECK(nxdn_radio_arm96(1));
    sim.physical_release = 400;
    transmit96();
    CHECK(sim.pa_was_keyed && !sim.keyed && sim.cleaned == 1);
    CHECK(sim.scale >= MODEM_MOD_SCALE_ONE && sim.scale < TX96_DEV_SCALE);
    CHECK((factory_bias * sim.scale) / MODEM_MOD_SCALE_ONE == 255u);
    CHECK((factory_bias * (sim.scale + 1u)) / MODEM_MOD_SCALE_ONE > 255u);
    return true;
}

static bool check_complete_call(void)
{
    nxdn_tx expected;
    uint8_t nxdn[2 * NXDN_FRAME_SYMS];
    reset();
    sim.physical_release = 2400;
    tx96_individual = true;
    transmit96();
    CHECK(sim.attempted == 1 && sim.ended >= sim.physical_release && sim.ended <= sim.physical_release + 320);
    CHECK(sim.prepared == 1 && sim.low_power && sim.cleaned == 1 && !sim.keyed && !tx96_pending);
    CHECK(sim.scale == 1264 && sim.min_space > TX_FIFO / 2 && sim.enc >= 116 && sim.enc % 4 == 0);
    const unsigned lead = 576;
    for (unsigned i = 0; i < lead; ++i) {
        CHECK(sim.symbols[i] == ((i & 2) ? 3 : 1));
    }
    unsigned len = nxdn_tx_begin96(&expected, 123, 4, 1, NXDN_CALL_INDIVIDUAL, nxdn);
    CHECK(memcmp(sim.symbols + lead, nxdn, len) == 0);
    unsigned offset = lead + len;
    for (unsigned i = 0; i < sim.enc; i += 4) {
        len = nxdn_tx_voice96(&expected, (const uint8_t (*)[9])&sim.ambe[i], nxdn);
        CHECK(memcmp(sim.symbols + offset, nxdn, len) == 0);
        offset += len;
    }
    len = nxdn_tx_end96(&expected, nxdn);
    CHECK(offset + len <= sim.n && memcmp(sim.symbols + offset, nxdn, len) == 0);
    return true;
}

static bool test_short_and_faults(void)
{
    reset();
    sim.physical_release = 84; // one complete group of PCM is not ready yet
    transmit96();
    CHECK(sim.ended > 84 && sim.enc == 4 && sim.cleaned == 1);
    reset();
    sim.logical_release = 500; // the upper time-out/stop path wins even while the button is down
    transmit96();
    CHECK(sim.ended >= 500 && sim.ended < 820);
    reset();
    sim.physical_release = 0;
    sim.raw_release = 0;
    transmit96();
    CHECK(!sim.attempted && !sim.prepared);
    reset();
    active = true;
    transmit96();
    CHECK(!sim.attempted && !sim.prepared);
    reset();
    sim.key_fails = true;
    transmit96();
    CHECK(sim.attempted == 1 && sim.cleaned == 1 && !sim.ended && !tx96_pending);
    reset();
    sim.mic_fails = true;
    transmit96();
    CHECK(sim.attempted == 1 && sim.cleaned == 1 && sim.ended > sim.key_at && sim.ended - sim.key_at < 180);
    reset();
    sim.logical_release = 205;
    sim.no_irq_after = 200;
    transmit96();
    CHECK(sim.attempted == 1 && sim.cleaned == 1 && sim.ended > 205 && sim.ended <= 525);
    reset();
    sim.no_irq_after = 200; // with PTT still down, a stalled modem must not keep the carrier up
    transmit96();
    CHECK(sim.cleaned == 1 && sim.ended >= 200 && sim.ended <= 300);
    reset();
    sim.encode_ms = 60; // make more speech than the modem lead can cover
    transmit96();
    CHECK(sim.cleaned == 1 && sim.ended > 0 && sim.ended < 450 && p25_phy_tx_underrun > 0);
    return true;
}

static bool test_release_before_key(void)
{
    reset();
    sim.physical_release = sim.raw_release = 10; // before the modem's RF setup wait completes
    transmit96();
    CHECK(sim.attempted == 1 && sim.cleaned == 1 && !sim.pa_was_keyed && sim.n == 0);
    CHECK(rf96_state == RF96_IDLE && sim.rx_returns == 1 && sim.cal_restores == 1 && !p25_phy_active());
    return true;
}

static bool test_repress_does_not_extend_call(void)
{
    reset();
    sim.physical_release = 214;
    sim.repress_at = 225; // a new sampled press during encoder work; no release event from UI
    transmit96();
    CHECK(sim.attempted == 1 && sim.ended >= 214 && sim.ended <= 534 && !sim.keyed);
    reset();
    sim.raw_release = 214;
    sim.raw_repress_at = 218; // the low-high-low glitch fits between input scans; the ISR must still latch release
    transmit96();
    CHECK(sim.attempted == 1 && sim.ended >= 214 && sim.ended <= 454 && !sim.keyed);
    return true;
}

static bool test_raw_release_before_poll(void)
{
    reset();
    sim.raw_release = 29; // the sampled token still looks down when the PA would key at +31 ms
    sim.physical_release = 40;
    transmit96();
    CHECK(!sim.pa_was_keyed && !sim.n && sim.rx_returns == 1);
    return true;
}

static bool test_plain_ptt_and_cable_interlock(void)
{
    reset();
    sim.physical_release = 285;
    transmit96();
    bool plain = sim.pa_was_keyed && sim.n && !sim.keyed;
    reset();
    sim.cable_recent = true;
    transmit96();
    CHECK(plain);
    CHECK(!sim.pa_was_keyed && !sim.n);
    reset();
    sim.cable_at = 30; // cable input arrives while RF is settling: must still veto the PA edge
    transmit96();
    CHECK(sim.attempted == 1 && !sim.pa_was_keyed && !sim.n);
    return true;
}


static bool test_legacy_shutdown_not_lost(void)
{
    reset();
    dmr_drive = 100;
    rf_pa_up();
    test_rf_dispatch(RF_OFF | RF_RX | RF_NXDN96); // stale NXDN96 wake with fresh ordinary DMR shutdown
    CHECK(!sim.keyed && !rf_on_air && sim.rx_returns == 1 && sim.cal_restores == 1);
    return true;
}

static bool test_rf_handles_release_without_sender(void)
{
    reset();
    tx_active = true;
    CHECK(radio_phy_tx96_begin(1, tx96_frequency));
    sim.raw_release = sim.now + 10;
    // The input task has not delivered an edge and the sender never runs again.
    vTaskDelay(400);
    CHECK(!sim.keyed && sim.ended >= sim.raw_release && sim.ended - sim.raw_release <= 300);
    CHECK(rf96_state == RF96_IDLE && sim.rx_returns == 1);
    reset();
    tx_active = true;
    CHECK(radio_phy_tx96_begin(1, tx96_frequency));
    sim.queued = false;
    sim.raw_release = sim.now + 10;
    vTaskDelay(400);
    CHECK(!sim.keyed && sim.ended - sim.raw_release <= 250);
    sim.queued = true;
    radio_phy_tx96_end();
    return true;
}

static bool test_release_during_clock_read(void)
{
    bool keep_tail = true;
    for (unsigned reader = 0; reader < 2; reader++) {
        reset();
        tx_active = true;
        CHECK(radio_phy_tx96_begin(1, tx96_frequency));
        sim.raw_release = sim.now + 1;
        inject_tick_after_peek = true; // the next clock read overlaps the 1 ms release interrupt
        if (reader == 0) {
            rf96_step();
            keep_tail &= sim.keyed && rf96_state == RF96_KEYED;
        } else {
            keep_tail &= radio_phy_tx96_active();
        }
        CHECK(rf96_released && !timer_pending && !irqs_masked);
        vTaskDelay(100);
        keep_tail &= sim.keyed && radio_phy_tx96_active();
        vTaskDelay(150);
        CHECK(!sim.keyed && rf96_state == RF96_IDLE);
    }
    CHECK(keep_tail);
    return true;
}

static bool test_input_stall_ends_rf(void)
{
    reset();
    tx_active = true;
    CHECK(radio_phy_tx96_begin(1, tx96_frequency));
    sim.input_pause_at = sim.now + 10; // no fresh input-task samples though raw PTT stays low
    uint32_t stale = sim.input_pause_at + PTT96_SAMPLE_STALE_MS;
    vTaskDelay(400);
    CHECK(!sim.keyed && sim.ended <= stale + RF96_RELEASE_MS);
    CHECK(rf96_state == RF96_IDLE && sim.rx_returns == 1);
    return true;
}

static bool test_cleanup_waits_for_rf(void)
{
    reset();
    CHECK(p25_phy_tx_begin96(1, tx96_frequency) == 0);
    sim.rf_pause_at = sim.now;
    sim.rf_resume_at = sim.now + 180;
    p25_phy_tx_end();
    CHECK(sim.now >= sim.rf_resume_at && !sim.keyed && !tx_active && sim.rx_returns == 1);
    CHECK(sim.ended - sim.rf_pause_at <= 35);
    return true;
}

static bool test_permanent_rf_stall_resets(void)
{
    reset();
    CHECK(p25_phy_tx_begin96(1, tx96_frequency) == 0);
    sim.queued = false;
    expect_reset = true;
    if (setjmp(reset_trap) == 0) {
        p25_phy_tx_end();
        CHECK(false);
    }
    expect_reset = false;
    CHECK(!sim.keyed && p25_phy_tx_active()); // failed closed, no falsely acknowledged RX
    return true;
}

static bool test_air_time_from_key_request(void)
{
    reset();
    transmit96();
    CHECK(sim.ended >= 14500 && sim.ended <= 15000 && !sim.keyed);
    return true;
}

static bool test_air_time_backstop(void)
{
    reset();
    // Neither sender nor RF task runs after arming. Only the timer ISR runs, across 32-bit clock wrap.
    tx_active = true;
    sim.now = UINT32_MAX - 200;
    sim.last_key_sample = ptt96_sample_ms = sim.now;
    uint32_t requested = sim.now;
    CHECK(radio_phy_tx96_begin(1, tx96_frequency));
    sim.queued = false;
    vTaskDelay(15000);
    CHECK(sim.pa_was_keyed && !sim.keyed && sim.ended - requested < 330); // stalled RF cannot refresh the heartbeat
    CHECK(!radio_phy_tx96_active());
    sim.queued = true;
    radio_phy_tx96_end();
    CHECK(rf96_state == RF96_IDLE && !rf96_guard && sim.rx_returns == 1);
    return true;
}

int main(void)
{
    bool ok = check_complete_call();
    ok &= check_vhf_scale_reaches_fifo();
    ok &= test_short_and_faults();
    ok &= test_release_before_key();
    ok &= test_repress_does_not_extend_call();
    ok &= test_raw_release_before_poll();
    ok &= test_plain_ptt_and_cable_interlock();
    ok &= test_legacy_shutdown_not_lost();
    ok &= test_rf_handles_release_without_sender();
    ok &= test_release_during_clock_read();
    ok &= test_input_stall_ends_rf();
    ok &= test_cleanup_waits_for_rf();
    ok &= test_permanent_rf_stall_resets();
    ok &= test_air_time_from_key_request();
    ok &= test_air_time_backstop();
    if (!ok) {
        return 1;
    }
    puts("NXDN96 simulated TX: VHF/UHF modulation, FIFO stream, tail, PTT, low power, timeout and fault cleanup passed");
    return 0;
}
