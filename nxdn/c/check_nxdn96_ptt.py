"""Compile the handset UART0 receive path and NXDN96 physical-key gate against a register model."""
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
    uart = (src / 'drivers/uart.c').read_text(encoding='utf-8')
    inp = (src / 'services/input.c').read_text(encoding='utf-8')
    cable = (src / 'services/cable_link.c').read_text(encoding='utf-8')
    test = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "uart.h"
#include "keys.h"
#define RAM_CODE
#define pdFALSE 0
#define portYIELD_FROM_ISR(x) ((void)(x))
#define CABLE_LINK_BUFFER_SIZE 16
#define BITSET(pin) (1u << ((pin) & 31))
#define GPIO_BIT(pin) BITSET(pin)
#define GPIO_EXT(pin) (raw_low && (pin) == 43u ? ~BITSET(pin) : UINT32_MAX)
#define PIN_KEYPAD_ROW0 71u
#define PIN_KEYPAD_ROW4 75u
#define IO_DIPLEX2 panel_mux
#define GPIO_DR(pin) ((void)(pin), row_latch)
#define GPIO_DDR(pin) ((void)(pin), row_dirs)
struct byte { uint8_t value, errors; } fifo[8];
static unsigned front, back, n_received;
static uint32_t scratch, ier, now, last_byte_ms, last_byte_tick, request_length;
static uint32_t unpaired_error;
static uint32_t scheduler_tick, extra_scheduler_delay;
static bool raw_low, handling, tx_busy, rx_shifting, cps_busy, drain_on_delay, timer_stalled;
static uint32_t delay_samples, panel_mux, row_latch, row_dirs;
static void *task_handle;
static volatile uint8_t request[CABLE_LINK_BUFFER_SIZE];
typedef int BaseType_t;
typedef void *SemaphoreHandle_t;
typedef int StaticSemaphore_t;
#define REG(a) (*bus(a))
static uint32_t *bus(uint32_t address);
static void xSemaphoreGiveFromISR(SemaphoreHandle_t s, BaseType_t *wake) { (void)s; (void)wake; }
static void vTaskNotifyGiveFromISR(void *task, BaseType_t *woken) { (void)task; (void)woken; }
typedef uint32_t TickType_t;
static uint32_t xTaskGetTickCountFromISR(void) { return timer_stalled ? scheduler_tick : now; }
static uint32_t xTaskGetTickCount(void) { return xTaskGetTickCountFromISR(); }
static uint32_t systime_get_ms(void) { return now; }
static bool hotspot_rx_byte(uint8_t c, bool first) { (void)c; (void)first; return false; }
static bool panel_bus_try_take(void) { return true; }
static void panel_bus_give(void) {}
static void delay_us(uint32_t us) { assert(us == 100); delay_samples++; }
static bool cable_link_is_busy(void) { return cps_busy; }
static uint32_t irq_save(void) { return 0; }
static void irq_restore(uint32_t psr) { (void)psr; }
static void vTaskDelay(uint32_t ticks);
#define pdMS_TO_TICKS(x) (x)
'''
    test += part(uart, '// The two UARTs', 'static void RAM_CODE uart0_isr(')
    test += part(uart, 'bool uart0_rx_idle(', 'uint32_t uart0_divisor(')
    if 'static volatile bool request_only_break' in cable:
        test += 'static volatile bool request_only_break;\n'
    test += part(cable, 'static void RAM_CODE rx_byte(', '// No byte for')
    keys = (src / 'drivers/keys.c').read_text(encoding='utf-8')
    test += part(keys, '#define PIN_KEY_1', 'void keys_init(')
    test += part(keys, 'bool RAM_CODE keys_nxdn96_ptt_down(', 'uint32_t keys_read_keypad(')
    test += part(inp, '#define PTT96_SAMPLE_STALE_MS', 'static uint32_t long_ms(')
    test += r'''
static uint32_t *bus(uint32_t address)
{
    if (address == UART0_BASE + 0x04) return &ier;
    switch (address - UART0_BASE) {
        case 0x08: // line status first, then FIFO, then no interrupt
            scratch = front == back ? 1u : fifo[front].errors ? 6u : 4u;
            break;
        case 0x14: // error bits clear when LSR is read; the byte remains in the FIFO
            scratch = (tx_busy ? 0 : 0x40u) | (front == back ? unpaired_error : 1u | fifo[front].errors);
            if (front != back) fifo[front].errors = 0;
            unpaired_error = 0;
            break;
        case 0x7c:
            scratch = tx_busy || rx_shifting ? 1u : 0;
            break;
        case 0x00:
            assert(front != back);
            scratch = fifo[front++].value;
            n_received++;
            break;
        default:
            scratch = 0;
            break;
    }
    return &scratch;
}
static void vTaskDelay(uint32_t ticks)
{
    if (!timer_stalled) now += ticks;
    scheduler_tick += ticks + extra_scheduler_delay;
    if (drain_on_delay) {
        drain_on_delay = false;
        rx_shifting = false;
        receive(UART0_BASE);
    }
}
static void put(uint8_t c, uint8_t errors)
{
    assert(front == back);
    front = back = 0;
    fifo[back++] = (struct byte){c, errors};
}
static void poll_ptt(void)
{
    static bool last;
    bool down = (keys_read_buttons() & KEYS_BUTTON_PTT) != 0;
    sample_manual_ptt(down, last != down);
    last = down;
}
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "NXDN96 shared PTT line %d: %s\n", __LINE__, #x); return 1; } } while (0)
int main(void)
{
    rx0_handler = rx_byte;
    now = 100;
    poll_ptt(); // observed idle; no auxiliary key input
    raw_low = true;
    put(0, 0x18); // break + framing on the actual shared PTT/UART0 line
    CHECK(!uart0_rx_idle()); // this LSR read must not steal the BREAK classification from the ISR
    receive(UART0_BASE);
    CHECK(n_received == 1); // CPS handling of an isolated break is covered by check_nxdn96_local.py
    request_length = 0;
    now += 21;
    poll_ptt();
    uint32_t press = input_manual_ptt_token();
    CHECK(delay_samples == PTT_STABLE_SAMPLES && press == 1 && input_nxdn96_ptt_valid(press));
    CHECK(!input_nxdn96_ptt_valid(press + 2)); // a stale/foreign caller must not retire the actual press
    ++now;
    sample_manual_ptt(true, false);
    CHECK(input_nxdn96_ptt_valid(press));
    put(0, 0); // a correctly framed serial zero is NOT a physical press
    CHECK(!input_nxdn96_ptt_valid(press)); // pending FIFO, even before its receive ISR runs
    receive(UART0_BASE);
    CHECK(request_length == 1 && request[0] == 0); // a real cable byte is still delivered
    now += 1010;
    sample_manual_ptt(true, false);
    CHECK(!input_nxdn96_ptt_valid(press) && !input_manual_ptt_token()); // no resurrection when cable goes quiet

    raw_low = false;
    sample_manual_ptt(false, true);
    raw_low = true;
    sample_manual_ptt(true, true);
    press = input_manual_ptt_token();
    CHECK(press == 3 && input_nxdn96_ptt_valid(press));
    put(0, 0x18);
    receive(UART0_BASE);
    CHECK(!input_nxdn96_ptt_valid(press)); // a new BREAK during a proven hold is ambiguous, so end it

    raw_low = false;
    now = UINT32_MAX - 10;
    sample_manual_ptt(false, true);
    raw_low = true;
    ++now;
    sample_manual_ptt(true, true);
    press = input_manual_ptt_token();
    CHECK(press == 5 && input_nxdn96_ptt_valid(press));
    now += 20;
    sample_manual_ptt(true, false);
    CHECK(input_nxdn96_ptt_valid(press)); // sample age and fresh renewal across clock wrap
    now += 50;
    sample_manual_ptt(true, false);
    CHECK(!input_manual_ptt_token() && !input_nxdn96_ptt_valid(press)); // a paused task cannot renew an expired press

    raw_low = false;
    sample_manual_ptt(false, true);
    raw_low = tx_busy = true;
    sample_manual_ptt(true, true);
    tx_busy = false;
    CHECK(!input_manual_ptt_token()); // UART transmit can also couple into the line
    raw_low = false;
    sample_manual_ptt(false, true);
    raw_low = true;
    put(0, 0x1a); // even a zero with framing/break isn't evidence of PTT if overrun also set
    receive(UART0_BASE);
    sample_manual_ptt(true, true);
    CHECK(!input_manual_ptt_token());

    now += 1010;
    raw_low = false;
    poll_ptt();
    raw_low = true;
    put(0, 0);
    receive(UART0_BASE);
    poll_ptt(); // a fully received serial zero also fails even when the pending FIFO is empty
    CHECK(!input_manual_ptt_token());

    now += 1010;
    raw_low = false;
    poll_ptt();
    ++now;
    cps_busy = raw_low = true;
    poll_ptt();
    CHECK(!input_manual_ptt_token());
    now += 1010;
    cps_busy = false;
    poll_ptt(); // the same uninterrupted low is not a new press
    bool blocked_press_stays_blocked = !input_manual_ptt_token();

    request_length = 0;
    raw_low = false;
    ++now;
    poll_ptt();
    raw_low = true;
    put(0, 0x18);
    drain_on_delay = true; // first GPIO sample sees pending hardware; ISR can classify after unmask
    ++now;
    poll_ptt();
    if (drain_on_delay) { // old path never waits for its own BREAK
        drain_on_delay = false;
        receive(UART0_BASE);
    }
    ++now;
    poll_ptt();
    press = input_manual_ptt_token();
    bool pending_own_break_works = press && input_nxdn96_ptt_valid(press);

    request_length = 0;
    raw_low = false;
    ++now;
    poll_ptt();
    raw_low = true;
    ++now;
    poll_ptt();
    press = input_manual_ptt_token();
    CHECK(press && input_nxdn96_ptt_valid(press));
    rx_shifting = true; // line busy, before any byte is ready for the ISR
    bool rx_shift_blocks = !input_nxdn96_ptt_valid(press);
    rx_shifting = false;

    raw_low = false;
    unpaired_error = 0x02; // LSR error without a received byte; no later ISR is guaranteed
    CHECK(uart0_rx_idle());
    now += 1010;
    poll_ptt();
    raw_low = true;
    ++now;
    poll_ptt();
    press = input_manual_ptt_token();
    bool unpaired_error_clears = press && input_nxdn96_ptt_valid(press);

    raw_low = false;
    ++now;
    poll_ptt();
    raw_low = timer_stalled = drain_on_delay = true;
    extra_scheduler_delay = 10;
    scheduler_tick = UINT32_MAX - 2u;
    put(0, 0x18);
    poll_ptt(); // Timer 1 is frozen, but the task resumed late across scheduler wrap
    bool stalled_retry_rejected = !input_manual_ptt_token();
    timer_stalled = false;
    extra_scheduler_delay = 0;

    uint32_t breaks;
    now = UINT32_MAX - 400u;
    uart0_note_activity();
    uint32_t event = now;
    now += PTT_CABLE_QUIET_MS - 1u;
    CHECK(!uart0_ptt_quiet(now, &breaks));
    ++now;
    CHECK(uart0_ptt_quiet(now, &breaks));
    now = event + 10u; // reached the old timestamp again after a full cycle
    bool expired_rx_stays_expired = uart0_ptt_quiet(now, &breaks);
    if (!stalled_retry_rejected || !expired_rx_stays_expired) {
        fprintf(stderr, "PTT clocks: reject_late_retry=%d expired_rx_stays_expired=%d\n",
                stalled_retry_rejected, expired_rx_stays_expired);
        return 1;
    }

    if (!blocked_press_stays_blocked || !pending_own_break_works || !rx_shift_blocks || !unpaired_error_clears) {
        fprintf(stderr, "shared-line edges: no_delayed_press=%d pending_own_break=%d rx_shift_block=%d unpaired_error_recovers=%d\n",
                blocked_press_stays_blocked, pending_own_break_works, rx_shift_blocks, unpaired_error_clears);
        return 1;
    }
    puts("NXDN96 shared PTT: live press, delayed BREAK, clock stall/wrap and UART status recovery checked");
    return 0;
}
'''
    cc = [a.cc, 'cc'] if a.zig else [a.cc]
    if a.zig and os.name == 'nt':
        cc += ['-target', 'x86_64-windows-gnu']
    with TemporaryDirectory(dir=HERE, prefix='nx96-ptt-') as tmp:
        work = Path(tmp)
        code = work / 'shared.c'
        code.write_text(test, encoding='utf-8')
        binary = work / ('shared.exe' if os.name == 'nt' else 'shared')
        subprocess.run([*cc, '-O2', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-Wno-unused-variable',
                        '-I', str(src / 'drivers'), str(code), '-o', str(binary)], check=True)
        return subprocess.run([str(binary)], timeout=5).returncode


if __name__ == '__main__':
    raise SystemExit(main())
