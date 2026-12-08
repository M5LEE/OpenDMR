"""Offline checks of the live-input gate and local consent for entering firmware update."""
import argparse
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent


def part(text, start, end):
    at = text.index(start)
    return text[at:text.index(end, at + len(start))]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('source', type=Path)
    ap.add_argument('--cc', default='gcc')
    ap.add_argument('--zig', action='store_true')
    a = ap.parse_args()
    src = a.source.resolve() / 'src'
    keys = (src / 'drivers' / 'keys.c').read_text(encoding='utf-8')
    cable = (src / 'services' / 'cable_link.c').read_text(encoding='utf-8')

    app = (src / 'app' / 'main.c').read_text(encoding='utf-8')
    if 'cable_link_cli = cli_command' in app:
        print('FAIL: this build exposes the unrestricted cable command interpreter')
        return 1
    test = r'''
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define RAM_CODE
#define pdMS_TO_TICKS(x) (x)
#define pdFALSE 0
typedef int BaseType_t;
#define PIN_KEYPAD_ROW0 71u
#define PIN_KEYPAD_ROW4 75u
#define GPIO_BIT(pin) (1u << ((pin) & 31))
#define GPIO_EXT(pin) ((void)(pin), bank)
#define GPIO_DR(pin) (*((void)(pin), &row_latch))
#define GPIO_DDR(pin) (*((void)(pin), &row_dirs))
#define IO_DIPLEX2 panel_mux
static uint32_t bank, now;
static volatile uint32_t panel_mux, row_latch = 0xf80u, row_dirs = 0xf80u;
static bool panel_busy;
#define CPS_REQUEST_IDLE_MS 5
#define CPS_REQUEST_LOST_MS 200
#define CPS_LINK_BUSY_MS 1000
#define CABLE_LINK_BUFFER_SIZE 16
#define CPS_WRITE_PREPARE 1
#define CPS_WRITE_DATA 2
#define CPS_WRITE_EEPROM 4
static bool update_asked, trxTransmissionEnabled, tx, handling, used, fast_confirmed, fast;
static uint32_t request_length, used_ms, speed_asked, fast_since, samples, last_byte_ms, last_byte_tick, tick;
static void *task_handle;
static bool uart_occupied;
static volatile uint8_t request[CABLE_LINK_BUFFER_SIZE], reply[11];
static uint8_t outbound[11];
static uint32_t outbound_n;
static uint32_t (*cable_link_cli)(volatile uint8_t *, volatile uint8_t *, uint32_t);
static uint32_t systime_get_ms(void) { return now; }
static bool radio_is_transmitting(void) { return tx; }
static uint32_t serial_update_area(void) { return 0x44400; }
static uint32_t serial_update_area_size(void) { return 0x10000; }
static bool panel_bus_try_take(void) { samples++; return !panel_busy; }
static void panel_bus_give(void) {}
static uint32_t irq_save(void) { return 0; }
static void irq_restore(uint32_t psr) { (void)psr; }
static uint32_t xTaskGetTickCountFromISR(void) { return tick; }
static bool hotspot_rx_byte(uint8_t byte, bool first) { (void)byte; (void)first; return false; }
static void vTaskNotifyGiveFromISR(void *task, BaseType_t *woken) { (void)task; (void)woken; }
static void portYIELD_FROM_ISR(BaseType_t woken) { (void)woken; }
#define uart0_rx_idle() (!uart_occupied)
static bool security_secured(void) { return false; }
static void uart0_set_divisor(uint32_t d) { (void)d; }
static void uart0_write(const uint8_t *data, uint32_t length) { memcpy(outbound, data, length); outbound_n = length; }
static uint32_t handle_read(void) { return 1; }
static uint32_t handle_write(void) { return 1; }
static uint32_t handle_command(void) { return 1; }
static uint32_t handle_speed(void) { return 1; }
static uint32_t handle_sector_crc(void) { return 1; }
static uint32_t handle_packed_read(void) { return 1; }
'''
    test += part(keys, '#define PIN_KEY_1', 'static bool column_down(')
    test += part(keys, '// The caller holds the LCD bus', 'uint32_t keys_read_buttons(')
    test += part(cable, 'static uint32_t handle_update(', "// 'D' 'S' divisor")
    test += part(cable, 'static uint32_t expected_length(', '#define XSTRINGIFY')
    test += part(cable, 'static volatile uint32_t quiet_until', 'static volatile bool restart_asked') if 'static volatile uint32_t quiet_until' in cable else part(cable, 'static volatile uint32_t ptt_busy_at', 'static volatile bool restart_asked')
    if 'static volatile bool request_only_break' in cable:
        test += 'static volatile bool request_only_break;\n'
    test += part(cable, 'static void RAM_CODE rx_byte(', '// Length of the request')
    test += part(cable, 'void cable_link_handle_pending(', '// The cable used lately')
    test += part(cable, 'bool cable_link_is_busy(', 'static void cable_link_task(')
    test += ('static void incoming(uint8_t c, bool ptt_break) { ' +
             ('rx_byte(c, ptt_break);' if 'rx_byte(uint8_t c, bool ptt_break)' in cable else
              '(void)ptt_break; rx_byte(c);') + ' }\n')
    test += r'''
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "local consent line %d: %s\n", __LINE__, #x); return 1; } } while (0)
static bool accepted_update(uint32_t count, bool monitor) {
    request_length = count;
    last_byte_ms = now - 2 * CPS_REQUEST_LOST_MS;
    last_byte_tick = tick - 2 * CPS_REQUEST_LOST_MS;
    update_asked = false;
    outbound_n = 0;
    cable_link_handle_pending(monitor);
    return update_asked && outbound_n == 11 && outbound[2] == 1;
}
static void deliver(const char *frame) {
    while (*frame) {
        incoming((uint8_t)*frame++, false);
        cable_link_handle_pending(false);
    }
}
static bool settled_update_frame(const char *frame) {
    request_length = outbound_n = samples = 0;
    update_asked = false;
    now = tick = UINT32_MAX - 2u;
    deliver(frame);
    if (!request_length || outbound_n || samples || update_asked) {
        return false;
    }
    // A byte still being received, even with no callback yet, cannot be treated as a quiet boundary.
    now += CPS_REQUEST_IDLE_MS + 1;
    uart_occupied = true;
    cable_link_handle_pending(false);
    uart_occupied = false;
    if (!request_length || outbound_n || samples || update_asked) {
        return false;
    }
    incoming(' ', false); // a line with trailing junk is still one frame until the first quiet boundary
    now += CPS_REQUEST_IDLE_MS + 1;
    cable_link_handle_pending(false);
    if (request_length || !outbound_n || samples || update_asked) {
        return false;
    }
    outbound_n = 0;
    deliver(frame);
    // Last byte can land just before a tick: five tick labels can span less than 5 ms.
    now += CPS_REQUEST_IDLE_MS;
    cable_link_handle_pending(false);
    if (!request_length || outbound_n || samples || update_asked) {
        return false;
    }
    ++now;
    cable_link_handle_pending(false);
    return !request_length && outbound_n == 11 && samples == 1 && update_asked;
}
static bool stalled_timer_update(const char *frame) {
    request_length = outbound_n = samples = 0;
    update_asked = false;
    now = tick = UINT32_MAX - 2u;
    deliver(frame);
    tick += CPS_REQUEST_IDLE_MS;
    cable_link_handle_pending(false);
    if (!request_length || outbound_n || samples || update_asked) {
        return false;
    }
    ++tick;
    cable_link_handle_pending(false);
    return !request_length && outbound_n == 11 && samples == 1 && update_asked;
}
static bool standalone_break_is_not_a_command(void) {
    now = tick = 2000;
    request_length = outbound_n = samples = 0;
    update_asked = false;
    incoming(0, true);
    now += CPS_REQUEST_IDLE_MS + 1;
    uart_occupied = true;
    cable_link_handle_pending(false);
    bool retained_while_uart_busy = request_length == 1 && !outbound_n && !samples && !update_asked;
    uart_occupied = false;
    cable_link_handle_pending(false);
    return retained_while_uart_busy && !request_length && !outbound_n && !samples && !update_asked;
}
static bool break_remains_part_of_nonempty_burst(void) {
    now = tick = 2000;
    request_length = outbound_n = samples = 0;
    update_asked = false;
    incoming(0, true);
    incoming('A', false); // two received bytes in one burst; framing must preserve order
    bool retained = request_length == 2 && request[0] == 0 && request[1] == 'A';
    now += CPS_REQUEST_IDLE_MS + 1;
    cable_link_handle_pending(false);
    return retained && !request_length && !samples && !update_asked;
}
static bool embedded_break_is_not_erased(const char *frame) {
    now = tick = 2000;
    request_length = outbound_n = samples = 0;
    update_asked = false;
    deliver(frame);
    incoming(0, true); // can't turn a malformed update frame into a valid shorter one
    now += CPS_REQUEST_IDLE_MS + 1;
    cable_link_handle_pending(false);
    return !request_length && outbound_n == 11 && outbound[2] == 0 && !samples && !update_asked;
}
static bool cable_busy_has_a_single_lifetime(void) {
    now = tick = UINT32_C(0x80000001);
    bool idle_long_after_boot = !cable_link_is_busy();
    request_length = 0;
    now = tick = UINT32_MAX - 400u;
    const uint32_t event = now;
    for (unsigned i = 0; i < 8; i++) incoming(i ? 0 : 'R', false);
    cable_link_handle_pending(false);
    bool busy_on_activity = cable_link_is_busy();
    now += CPS_LINK_BUSY_MS - 1u;
    bool remains_busy_across_wrap = cable_link_is_busy();
    ++now;
    bool expires = !cable_link_is_busy();
    now = event + 10u; // reached the same clock value again after a full cycle
    bool does_not_revive = !cable_link_is_busy();
    if (!idle_long_after_boot || !busy_on_activity || !remains_busy_across_wrap || !expires || !does_not_revive) {
        fprintf(stderr, "CPS busy lifetime: idle_boot=%d starts=%d crosses_wrap=%d expires=%d stays_expired=%d\n",
                idle_long_after_boot, busy_on_activity, remains_busy_across_wrap, expires, does_not_revive);
        return false;
    }
    return true;
}
int main(void) {
    const uint32_t sk1 = GPIO_BIT(PIN_KEY_3), sk2 = GPIO_BIT(PIN_KEY_4), ptt = GPIO_BIT(PIN_PTT);
    bank = sk2; // both PTT and SK1 pulled low cannot substitute for SK2
    const char request_type[] = "DUUPD!";
    CHECK(cable_busy_has_a_single_lifetime());
    memcpy((uint8_t *)request, request_type, sizeof(request_type));
    CHECK(!accepted_update(6, false) && outbound_n == 11 && outbound[2] == 0);
    bank = sk1 | sk2 | ptt;
    bank &= ~sk2;
    CHECK(!accepted_update(6, true));
    tx = true;
    CHECK(!accepted_update(6, false));
    tx = false;

    samples = 0;
    bool rejected_bad_lengths = true;
    for (uint32_t size = 1; size <= 7; ++size) {
        if (size != 6) {
            bool accepted = accepted_update(size, false);
            rejected_bad_lengths &= !accepted && !update_asked && !request_length && !samples;
        }
    }
    CHECK(rejected_bad_lengths); // incomplete/overlong frames cannot reach handset consent
    CHECK(accepted_update(6, false) && samples == 1);
    bool rounded = settled_update_frame(request_type);
    bool fallback = stalled_timer_update(request_type);
    if (!rounded || !fallback) {
        fprintf(stderr, "update frame boundary: rounded=%d stalled timer=%d\n", rounded, fallback);
        return 1;
    }
    panel_busy = true;
    CHECK(!accepted_update(6, false));
    panel_busy = false;
    row_latch ^= GPIO_BIT(PIN_KEYPAD_ROW0);
    CHECK(!accepted_update(6, false) && panel_mux == 0);
    row_latch ^= GPIO_BIT(PIN_KEYPAD_ROW0);
    bool isolated = standalone_break_is_not_a_command();
    bool burst = break_remains_part_of_nonempty_burst();
    if (!isolated || !burst) {
        fprintf(stderr, "CPS frame boundary: isolated_break=%d preserved_burst=%d\n", isolated, burst);
        return 1;
    }
    CHECK(embedded_break_is_not_erased(request_type));
    puts("Firmware update gate: physical SK2, blocked PTT/SK1, UART framing and two-clock boundary checked.");
    return 0;
}
'''
    cc = [a.cc, 'cc'] if a.zig else [a.cc]
    if a.zig and os.name == 'nt':
        cc += ['-target', 'x86_64-windows-gnu']
    with TemporaryDirectory(dir=HERE, prefix='nx96-local-') as tmp:
        d = Path(tmp)
        file = d / 'local.c'
        file.write_text(test, encoding='utf-8')
        binary = d / ('local.exe' if os.name == 'nt' else 'local')
        subprocess.run([*cc, '-O2', '-Wall', '-Wextra', '-Werror', str(file), '-o', str(binary)], check=True)
        return subprocess.run([str(binary)], timeout=5).returncode


if __name__ == '__main__':
    raise SystemExit(main())
