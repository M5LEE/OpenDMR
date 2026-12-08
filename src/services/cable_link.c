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
 * OpenDMR, service: the programming cable link. After OpenDM32 user/SOURCE/functions/cps.c
 * (request framing, tick_com_request()), event driven: the UART interrupt wakes the cable link task with a notification.
 *
 *   'R' area(1) address(4) length(2)    read -> 'R' length(2) data, or '-'; area 1: the data flash window,
 *                                       area 9: radio info (dm32dbg.py info), area 10: raw addresses of the language
 *                                       slots and font files (language.h, font_cjk.h), area 11: raw addresses of the
 *                                       debug area (debug_log.h, tools/debug/debug_log.py)
 *   'D' ...                             debug commands, see debug.c
 */

#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "hw.h"
#include "uart.h"
#include "systime.h"
#include "cable_link.h"
#include "flash.h"
#include "hal.h"
#include "settings.h"
#include "codeplug.h"
#include "datetime.h"
#include "hotspot.h"
#include "dmr_ids.h"
#include "panel.h"
#include "radio.h"
#include "serial_update.h"
#include "dmr_compat.h"
#include "cps_screen.h"
#include "security.h"
#include "extra_options.h"
#include "language.h"
#include "font_cjk.h"
#include "debug_log.h"
#include "crc.h"
#include "keys.h"

#define CPS_REQUEST_IDLE_MS   5   // a request without a known length is complete after this silence
#define CPS_REQUEST_LOST_MS   200 // a request with a known length that stopped short: a debug one is handled anyway, any
                                  // other dropped (refused), else it would take the next request's bytes as its own
#define CPS_LINK_BUSY_MS      1000
#define CPS_ACCESS_FLASH      1 // the window of the data flash (flash.h), as the CPS sees it
#define CPS_ACCESS_EEPROM     2 // the same window on the DM-32 (the emulated EEPROM is at its start)
#define CPS_ACCESS_MCU_ROM    5 // memory, at the address + 0x8000000 (the STM32 flash base of the MD-UV380 CPS)
#define MCU_ROM_OFFSET        0x8000000
#define CPS_ACCESS_RADIO_INFO 9
#define CPS_ACCESS_LANGUAGES  10       // raw addresses of the language slots and the font files (language.h, font_cjk.h)
#define CPS_ACCESS_DEBUG_LOG  11       // raw addresses of the debug area (debug_log.h), read only
#define CPS_RAW_SECTOR        0x800000 // 'X' 1: a sector number with this bit is a raw sector of that area
#define CPS_RAW_CRC           0x80000000 // 'D' 'K': an address with this bit is a raw one of that area
#define CPS_RADIO_TYPE_DM32   11 // what the OpenDM32 releases report
#define CPS_WRITE_PREPARE     1  // 'X': a sector into the buffer
#define CPS_WRITE_DATA        2  // 'X': bytes into it
#define CPS_WRITE_SECTOR      3  // 'X': the buffer to the flash
#define CPS_WRITE_EEPROM      4  // 'X': the EEPROM, in the flash sectors on the DM-32
#define CPS_CALIBRATION       0x10000    // the OpenGD77 calibration: not this radio's (the factory one is read only)
#define DMR_IDS_AREA_1        0x50000    // the DMR ID database (dmr_ids.c): its header and first records (0x20000 +
#define DMR_IDS_AREA_1_END    0x90000    // 0x30000: the CPS adds 0x20000 to its flash addresses on the DM-32)
#define DMR_IDS_AREA_2        0xAF000    // the rest (from 0xAF400 or 0xD8000)
#define DMR_IDS_AREA_2_END    FLASH_WINDOW_SIZE // as far as the CPS writes: init again after its last sector
#define CPS_RESTART_DELAY_MS  500        // the reply goes out first
#define UPDATE_RADIO_OFF_MS   300        // the radio task's time to turn the receiver off before an update

#define CABLE_LINK_TASK_PRIORITY 6 // above the radio and DMR tasks (below the RF task): the debug requests are answered while another task never yields

static volatile uint8_t request[CABLE_LINK_BUFFER_SIZE];
static volatile uint8_t reply[CABLE_LINK_BUFFER_SIZE];
static volatile uint32_t request_length = 0;
static volatile bool request_only_break;
static volatile uint32_t last_byte_ms = 0;   // 1 ms timer (systime: still counts when the tick stalls)
static volatile uint32_t last_byte_tick = 0; // FreeRTOS tick (still counts when the 1 ms timer stops)
static volatile bool handling = false;
static volatile bool used = false;           // a request handled since the start
static volatile uint32_t used_ms = 0;        // when the last one was
static volatile uint32_t ptt_busy_at;
static volatile bool ptt_busy;
static volatile bool restart_asked = false;
static volatile bool update_asked = false;

// 'D' 'S': a faster speed (tools/ids/id_db.py), kept once the PC's 'D' 'Y' has come at it; back to 115200 when that
// doesn't come, or when the link has been quiet a while (the CPS starts at 115200)
#define SPEED_CONFIRM_MS 400 // a speed not confirmed: back to 115200 soon, a PC trying the next one waits little
#define SPEED_IDLE_MS    5000
#define SPEED_MIN_DIVISOR 4 // 1.3 Mbaud
static uint32_t speed_asked = 0; // the divisor to go to after this reply
static bool fast = false;
static bool fast_confirmed = false;
static uint32_t fast_since = 0;

// The CPS write (OpenDM32 functions/cps.c cpsHandleWriteCommand()): the sector being written, SECTOR_NONE,
// or SECTOR_IGNORED: the OpenGD77 calibration (accepted, not written)
#define SECTOR_NONE    (-1)
#define SECTOR_IGNORED (-2)

static int32_t write_sector = SECTOR_NONE;
static bool write_raw = false; // write_sector is a raw sector of the language area (CPS_RAW_SECTOR)
static uint8_t sector_buffer[FLASH_SECTOR_SIZE]; // also the packed read's and the font upload's

static StaticTask_t task_tcb;
static StackType_t task_stack[512];
static TaskHandle_t task_handle = NULL;

static void RAM_CODE rx_byte(uint8_t c, bool ptt_break)
{
    BaseType_t woken = pdFALSE;

    // The hotspot's MMDVM frames (hotspot.c) start with a byte no CPS request starts with
    if (hotspot_rx_byte(c, (request_length == 0) && !handling)) {
        return;
    }
    // Bytes arriving while a request is handled are dropped: the CPS and the tool wait for each reply
    if ((handling == false) && (request_length < CABLE_LINK_BUFFER_SIZE)) {
        request_only_break = ptt_break && request_length == 0;
        request[request_length++] = c;
    }
    last_byte_ms = systime_get_ms();
    last_byte_tick = xTaskGetTickCountFromISR();

    if (task_handle) {
        vTaskNotifyGiveFromISR(task_handle, &woken);
        portYIELD_FROM_ISR(woken);
    }
}

// No byte for ms milliseconds, by either clock: one of them may have stopped
static bool silent_for(uint32_t ms)
{
    return ((systime_get_ms() - last_byte_ms) >= ms) ||
           ((xTaskGetTickCountFromISR() - last_byte_tick) >= pdMS_TO_TICKS(ms));
}

// The frame boundary is a minimum interval, not just a timeout. Allow one extra tick for timestamp rounding
// on either clock (both 1 kHz on this port). TIMER1 has been seen to stop while the scheduler tick keeps going.
// Called with IRQs masked so the last-byte clocks and pending UART data are checked together.
static bool update_frame_ended(void)
{
    return ((systime_get_ms() - last_byte_ms > CPS_REQUEST_IDLE_MS) ||
            (xTaskGetTickCountFromISR() - last_byte_tick > pdMS_TO_TICKS(CPS_REQUEST_IDLE_MS))) && uart0_rx_idle();
}

// Length of the request, 0 while not known yet
static uint32_t expected_length(uint32_t received)
{
    if (request[0] == 'R') {
        return 8;
    }
    // an 'X' header not complete yet (#323): waited for, not taken after a short pause with the bytes of an earlier
    // request still in the buffer (a request that stops there is refused when it times out)
    if (request[0] == 'X') {
        if (received < 2) {
            return 2;
        }
        if (request[1] == CPS_WRITE_PREPARE) {
            return 5;
        }
        if (((request[1] == CPS_WRITE_DATA) || (request[1] == CPS_WRITE_EEPROM)) && (received < 8)) {
            return 8;
        }
    }
    if (((request[0] == 'X') || (request[0] == 'W')) && (received >= 8) &&
        ((request[1] == CPS_WRITE_DATA) || (request[1] == CPS_WRITE_EEPROM))) {
        uint32_t length = 8 + ((request[6] << 8) | request[7]);

        // more than the buffer holds (a length byte garbled on the cable): taken now and refused (handle_write()),
        // else it never completes and the link stays deaf until a power cycle (#125)
        return (length > CABLE_LINK_BUFFER_SIZE) ? 8 : length;
    }
    if (request[0] == 'D') {
        if (received < 2) {
            return 2; // no dispatch with a stale subcommand byte after a partial header
        }
        switch (request[1]) {
            case 'U': return 6; // the firmware update
            case 'S': return 4; // set speed
            case 'Y': return 2; // confirm speed
            case 'K': return 6; // sector CRC
            case 'Z': return 8; // packed read
            default: break;
        }
    }
    if ((request[0] == 'D') && (received >= 2) && (request[1] == 't')) {
        // the test interface (app/cli.c): two length bytes, then the command line
        uint32_t length = (received < 4) ? 4 : (4 + (((uint32_t)request[2] << 8) | request[3]));

        return (length > CABLE_LINK_BUFFER_SIZE) ? 4 : length;
    }
    return 0;
}

#define XSTRINGIFY(x) STRINGIFY(x)
#define STRINGIFY(x)  #x

// The build time as the CPS parses it: "yyyymmddhhmmss" (from __DATE__ "Nov  5 2026" and __TIME__ "08:19:12")
static void build_date_time(char *out, size_t size)
{
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char *date = __DATE__;
    const char *time = __TIME__;
    int month = 0;

    for (int i = 0; i < 12; i++) {
        if (strncmp(date, &months[i * 3], 3) == 0) {
            month = i + 1;
        }
    }
    snprintf(out, size, "%.4s%02d%02d%.2s%.2s%.2s", &date[7], month,
             ((date[4] == ' ') ? 0 : ((date[4] - '0') * 10)) + (date[5] - '0'), &time[0], &time[3], &time[6]);
}

// The language slots and the font files: the only raw addresses the CPS may read and write
static bool in_language_area(uint32_t address, uint32_t length)
{
    return (address >= LANGUAGE_FLASH_ADDRESS) && (address < FONT_FLASH_END) && (length <= (FONT_FLASH_END - address));
}

static uint32_t handle_read(void)
{
    uint32_t address = ((uint32_t)request[2] << 24) | ((uint32_t)request[3] << 16) | (request[4] << 8) | request[5];
    uint32_t length = (request[6] << 8) | request[7];

    if (length > (CABLE_LINK_BUFFER_SIZE - 3)) {
        length = CABLE_LINK_BUFFER_SIZE - 3;
    }
    cps_screen_transfer(request[1], address, length, false);

    if (request[1] == CPS_ACCESS_MCU_ROM) {
        memcpy((uint8_t *)&reply[3], (const uint8_t *)(address + MCU_ROM_OFFSET), length);
        reply[0] = 'R';
        reply[1] = (length >> 8) & 0xFF;
        reply[2] = length & 0xFF;
        return length + 3;
    }

    if ((((request[1] == CPS_ACCESS_FLASH) || (request[1] == CPS_ACCESS_EEPROM)) &&
         flash_read(address, (uint8_t *)&reply[3], length)) ||
        ((request[1] == CPS_ACCESS_LANGUAGES) && in_language_area(address, length) &&
         flash_read_raw(address, (uint8_t *)&reply[3], length)) ||
        ((request[1] == CPS_ACCESS_DEBUG_LOG) && (address >= DEBUG_AREA_BASE) &&
         (address < (DEBUG_AREA_BASE + (DEBUG_AREA_SECTORS * FLASH_SECTOR_SIZE))) &&
         (length <= ((DEBUG_AREA_BASE + (DEBUG_AREA_SECTORS * FLASH_SECTOR_SIZE)) - address)) &&
         flash_read_raw(address, (uint8_t *)&reply[3], length))) {
        reply[0] = 'R';
        reply[1] = (length >> 8) & 0xFF;
        reply[2] = length & 0xFF;
        return length + 3;
    }

    if (request[1] == CPS_ACCESS_RADIO_INFO) {
        struct __attribute__((__packed__)) {
            uint32_t struct_version;
            uint32_t radio_type;
            char git_revision[16];
            char build_date_time[16];
            uint32_t flash_id;
            uint16_t features;
        } radio_info;

        memset(&radio_info, 0, sizeof(radio_info));
        radio_info.struct_version = 0x03;
        radio_info.radio_type = CPS_RADIO_TYPE_DM32;
#if defined(GITVERSION)
        snprintf(radio_info.git_revision, sizeof(radio_info.git_revision), "%s", XSTRINGIFY(GITVERSION));
#else
        snprintf(radio_info.git_revision, sizeof(radio_info.git_revision), "OpenDMR");
#endif
        build_date_time(radio_info.build_date_time, sizeof(radio_info.build_date_time));
        radio_info.flash_id = flash_part_id();
        length = sizeof(radio_info);
        memcpy((uint8_t *)&reply[3], &radio_info, length);

        reply[0] = 'R';
        reply[1] = (length >> 8) & 0xFF;
        reply[2] = length & 0xFF;
        return length + 3;
    }

    reply[0] = '-';
    return 1;
}

static uint32_t request_u32(int at)
{
    return ((uint32_t)request[at] << 24) | ((uint32_t)request[at + 1] << 16) | ((uint32_t)request[at + 2] << 8) |
           request[at + 3];
}

uint32_t (*cable_link_cli)(volatile uint8_t *request, volatile uint8_t *reply, uint32_t reply_size) = NULL;

uint8_t *cable_link_sector_buffer(void)
{
    return (write_sector == SECTOR_NONE) ? sector_buffer : NULL;
}

// 'X': the CPS writes the codeplug a 4 KB sector at a time, in the window of the flash; with CPS_RAW_SECTOR in the
// sector number of 'X' 1, a raw sector of the language slots and font files (its 'X' 2 addresses are raw too)
// 'D' 'Z' addr(4) len(2): bytes of the data flash window (up to a sector), packed: a byte c < 0x80, then c + 1 bytes as
// they are; c >= 0x80, then one byte repeated c - 0x80 + 3 times (the codeplug is mostly 0xFF and 0x00: the CPS reads
// it ten times faster) -> 'D' 'Z' ok(1) length(2) packed; ok 0: it did not fit the reply (the CPS reads it unpacked)
static uint32_t pack(const uint8_t *in, uint32_t n, volatile uint8_t *out, uint32_t room)
{
    uint32_t i = 0;
    uint32_t o = 0;

    while (i < n) {
        uint32_t run = 1;

        while (((i + run) < n) && (in[i + run] == in[i]) && (run < 130)) {
            run++;
        }
        if (run >= 3) {
            if ((o + 2) > room) {
                return 0;
            }
            out[o++] = (uint8_t)(0x80 + (run - 3));
            out[o++] = in[i];
            i += run;
            continue;
        }

        uint32_t start = i;
        uint32_t length = 0;

        while ((i < n) && (length < 128) &&
               !(((i + 2) < n) && (in[i] == in[i + 1]) && (in[i] == in[i + 2]))) { // literals until a run of 3
            i++;
            length++;
        }
        if ((o + 1 + length) > room) {
            return 0;
        }
        out[o++] = (uint8_t)(length - 1);
        for (uint32_t k = 0; k < length; k++) {
            out[o++] = in[start + k];
        }
    }
    return o;
}

// The sector buffer as the scratch: a CPS doesn't read packed while it writes a sector
static uint32_t handle_packed_read(void)
{
    uint32_t address = request_u32(2);
    uint32_t length = (request[6] << 8) | request[7];
    uint32_t n = 0;

    if ((length > 0) && (length <= FLASH_SECTOR_SIZE) && flash_read(address, sector_buffer, length)) {
        n = pack(sector_buffer, length, &reply[5], CABLE_LINK_BUFFER_SIZE - 5);
    }
    reply[0] = 'D';
    reply[1] = 'Z';
    reply[2] = (n > 0) ? 1 : 0;
    reply[3] = (uint8_t)(n >> 8);
    reply[4] = (uint8_t)n;
    return 5 + n;
}

static uint32_t handle_write(void)
{
    bool ok = false;

    switch (request[1]) {
        case CPS_WRITE_PREPARE:
            if (write_sector == SECTOR_NONE) {
                uint32_t sector = ((uint32_t)request[2] << 16) | ((uint32_t)request[3] << 8) | request[4];
                uint32_t address = sector * FLASH_SECTOR_SIZE;

                write_raw = ((sector & CPS_RAW_SECTOR) != 0);
                if (write_raw) {
                    address = (sector & ~CPS_RAW_SECTOR) * FLASH_SECTOR_SIZE;
                    if (in_language_area(address, FLASH_SECTOR_SIZE) &&
                        flash_read_raw(address, sector_buffer, FLASH_SECTOR_SIZE)) {
                        write_sector = (int32_t)(address / FLASH_SECTOR_SIZE);
                        ok = true;
                    }
                } else if (address == CPS_CALIBRATION) {
                    write_sector = SECTOR_IGNORED;
                    ok = true;
                } else if (flash_read(address, sector_buffer, FLASH_SECTOR_SIZE)) {
                    write_sector = (int32_t)sector;
                    ok = true;
                }
            }
            break;
        case CPS_WRITE_DATA: {
            uint32_t address = request_u32(2);
            uint32_t length = (request[6] << 8) | request[7];

            if (length > (CABLE_LINK_BUFFER_SIZE - 8)) {
                break; // a garbled length (expected_length()): refused, the CPS starts the sector again
            }
            cps_screen_transfer(CPS_ACCESS_FLASH, address, length, true);
            if (write_sector == SECTOR_IGNORED) {
                ok = true;
            } else if (write_sector >= 0) {
                for (uint32_t i = 0; i < length; i++) {
                    if (((address + i) / FLASH_SECTOR_SIZE) == (uint32_t)write_sector) {
                        sector_buffer[(address + i) % FLASH_SECTOR_SIZE] = request[8 + i];
                    }
                }
                ok = true;
            }
            break;
        }
        case CPS_WRITE_SECTOR:
            if (write_sector == SECTOR_IGNORED) {
                ok = true;
            } else if ((write_sector >= 0) && write_raw) {
                // a language slot or a font file sector: the CPS asks 'C' 8 after the last one
                ok = flash_write_sector_raw((uint32_t)write_sector * FLASH_SECTOR_SIZE, sector_buffer);
            } else if ((write_sector >= 0) && (((uint32_t)write_sector * FLASH_SECTOR_SIZE) < FLASH_WINDOW_SIZE)) {
                uint32_t address = (uint32_t)write_sector * FLASH_SECTOR_SIZE;

                security_keep_block(address, sector_buffer); // the CPS can't change the lock PIN
                extra_options_keep_block(address, sector_buffer);
                ok = codeplug_cps_channel_sector_allowed(address, sector_buffer) &&
                     flash_write_sector_raw(FLASH_WINDOW_BASE + address, sector_buffer);
                if (ok && (((address >= DMR_IDS_AREA_1) && (address < DMR_IDS_AREA_1_END)) ||
                           ((address >= DMR_IDS_AREA_2) && (address < DMR_IDS_AREA_2_END)))) {
                    dmr_ids_init(); // the DMR ID database (cpsHandleCommand() dmrIDCacheInit())
                }
            }
            write_sector = SECTOR_NONE;
            break;
        case CPS_WRITE_EEPROM:
            ok = true;
            break;
        default:
            break;
    }

    if (!ok) {
        write_sector = SECTOR_NONE;
        reply[0] = '-';
        return 1;
    }
    reply[0] = request[0];
    reply[1] = request[1];
    return 2;
}

// 'C' (cpsHandleCommand()): 0 - 5 the CPS's screen: only 5 (close) is taken, ours (cps_screen.c) opens with the first
// codeplug data read or written and says what it is. 6: 0 / 1 the settings saved and a restart (the codeplug is read
// again at start), 2 the settings saved, 7 the date and time. 8: the language slots or font files were written
static uint32_t handle_command(void)
{
    if (request[1] == 5) {
        cps_screen_close();
    }
    if (request[1] == 8) {
        language_rescan_ask(); // the languages and fonts written: read again by the UI task (language_poll())
    }
    if (request[1] == 6) {
        switch (request[2]) {
            case 0:
            case 1:
                settings_save_if_changed();
                restart_asked = true;
                break;
            case 2:
                settings_save_if_changed();
                break;
            case 7:
                datetime_set((uint32_t)request[3] | ((uint32_t)request[4] << 8) | ((uint32_t)request[5] << 16) |
                             ((uint32_t)request[6] << 24));
                break;
            default:
                break;
        }
    }
    reply[0] = '-';
    return 1;
}

// A whole chip reset by the watchdog: the main firmware's soft reset (SYS_SOFT_RSTN) leaves the clock and flash
// settings as they were and hangs, and a jump to the bootloader left the modem as it was
static void restart(void)
{
    watchdog_reset();
}

// 'D' 'U' "UPD!": the firmware update over the cable (services/serial_update.c, tools/debug/fw_update.py); not while
// transmitting. Reply 'D' 'U' ok(1) area(4) size(4): the RAM for the PC's update program (big endian)
static uint32_t handle_update(uint32_t received, bool from_monitor)
{
    bool ok = (received == 6) && !from_monitor && (request[2] == 'U') && (request[3] == 'P') &&
              (request[4] == 'D') && (request[5] == '!') && !radio_is_transmitting() && !trxTransmissionEnabled &&
              keys_firmware_update_consent();
    uint32_t area = serial_update_area(), size = serial_update_area_size();

    reply[0] = 'D';
    reply[1] = 'U';
    reply[2] = ok ? 1 : 0;
    for (int i = 0; i < 4; i++) {
        reply[3 + i] = area >> (24 - (8 * i));
        reply[7 + i] = size >> (24 - (8 * i));
    }
    update_asked = ok;
    return 11;
}

// 'D' 'S' divisor(2): the speed after the reply 'D' 'S' (1 ok); 'D' 'Y' at it keeps it, reply 'D' 'Y'
// 'D' 'K' address(4): the CRC-32 (zlib's) of the 4 KB sector of the window there, reply 'D' 'K' crc(4) (big endian);
// with CPS_RAW_CRC in the address, of a raw sector of the language slots and font files
static uint32_t handle_speed(void)
{
    uint32_t divisor = ((uint32_t)request[2] << 8) | request[3];
    bool ok = (divisor >= SPEED_MIN_DIVISOR) && (divisor <= uart0_divisor(115200));

    if (ok) {
        speed_asked = divisor;
    }
    reply[0] = 'D';
    reply[1] = 'S';
    reply[2] = ok ? 1 : 0;
    return 3;
}

static uint32_t handle_sector_crc(void)
{
    bool raw = ((request_u32(2) & CPS_RAW_CRC) != 0);
    uint32_t address = request_u32(2) & ~CPS_RAW_CRC & ~(FLASH_SECTOR_SIZE - 1);
    uint32_t crc = CRC32_IEEE.start;
    uint8_t buffer[256];
    bool ok = raw ? in_language_area(address, FLASH_SECTOR_SIZE) : (address < FLASH_WINDOW_SIZE);

    for (uint32_t at = 0; ok && (at < FLASH_SECTOR_SIZE); at += sizeof(buffer)) {
        ok = raw ? flash_read_raw(address + at, buffer, sizeof(buffer)) : flash_read(address + at, buffer, sizeof(buffer));
        if (ok) {
            crc = crc32_add(&CRC32_IEEE, crc, buffer, sizeof(buffer));
        }
    }
    if (!ok) {
        reply[0] = '-';
        return 1;
    }
    crc ^= CRC32_IEEE.xor_out;
    reply[0] = 'D';
    reply[1] = 'K';
    for (int i = 0; i < 4; i++) {
        reply[2 + i] = (uint8_t)(crc >> (24 - (8 * i)));
    }
    return 6;
}

static void speed_check(void)
{
    uint32_t now = systime_get_ms();

    if (fast && ((!fast_confirmed && ((now - fast_since) >= SPEED_CONFIRM_MS)) ||
                 (fast_confirmed && ((now - used_ms) >= SPEED_IDLE_MS)))) {
        fast = false;
        uart0_set_divisor(uart0_divisor(115200));
        if (!handling) { // a request cut short at the old speed: not completed by the bytes at the new one
            handling = true;
            request_length = 0;
            handling = false;
        }
    }
}

// Everything stops for good: no receiving (the channel off, the speaker muted), the LCD bus kept from the keypad,
// then the update with the interrupts off (no keys, knob, PTT or power switch any more) until it restarts the radio
static void update(void)
{
    radio_set_channel(NULL);
    vTaskDelay(pdMS_TO_TICKS(UPDATE_RADIO_OFF_MS));
    panel_bus_take();
    serial_update_run();
}

void cable_link_handle_pending(bool from_monitor)
{
    uint32_t received = request_length;
    uint32_t now = systime_get_ms();

    if ((received == 0) || handling) {
        return;
    }

    uint32_t expected = expected_length(received);

    const bool debug = received >= 2 && request[0] == 'D' && request[1] == 't' && cable_link_cli;
    if ((expected != 0) && (received < expected) && !debug && silent_for(CPS_REQUEST_LOST_MS)) {
        // bytes lost on the cable (#125): dropped and refused; a sector being written stays prepared (the CPS sends
        // the same 'X' 2 again, and checks the sector's CRC at the end)
        handling = true;
        reply[0] = '-';
        uart0_write((const uint8_t *)reply, 1);
        request_length = 0;
        handling = false;
        return;
    }
    if (!(((expected != 0) && (received >= expected)) ||
          ((expected == 0) && silent_for(CPS_REQUEST_IDLE_MS)) ||
          (debug && silent_for(CPS_REQUEST_LOST_MS)))) {
        return;
    }

    // The updater sends one frame and waits for a reply. A six-byte prefix is not the frame boundary.
    // Freeze the boundary, byte count and UART state together; do not hold IRQs off across the reply.
    uint32_t psr = irq_save();
    received = request_length;
    const bool lone_break = received == 1 && request_only_break;
    if (handling || received == 0 ||
        ((lone_break || (received >= 2 && request[0] == 'D' && request[1] == 'U')) && !update_frame_ended())) {
        irq_restore(psr);
        return;
    }
    // A BREAK is ignored only once the complete frame consists of that one byte. A prefix,
    // suffix or other bytes still shifting in cannot be erased from the frame.
    if (lone_break) {
        request_length = 0;
        request_only_break = false;
        irq_restore(psr);
        return;
    }
    handling = true;
    if ((request[0] == 'R') || (request[0] == 'X') || (request[0] == 'W') || (request[0] == 'C') ||
        (request[0] == 'D')) {
        ptt_busy_at = now; // the bytes on the cable can read as the PTT of the jack
        ptt_busy = true;
    }
    irq_restore(psr);

    uint32_t reply_length;

    // secured: nothing at all (security.h), not even the update
    switch (security_secured() ? 0 : request[0]) {
        case 'R':
            reply_length = handle_read();
            break;
        case 'X':
            reply_length = handle_write();
            break;
        case 'W': // the old fake write
            reply[0] = request[0];
            reply[1] = request[1];
            reply_length = 2;
            break;
        case 'C':
            reply_length = handle_command();
            break;
        case 'D':
            if (request[1] == 'U') {
                reply_length = handle_update(received, from_monitor);
            } else if (request[1] == 'S') {
                reply_length = handle_speed();
            } else if (request[1] == 'Y') {
                fast_confirmed = fast;
                reply[0] = 'D';
                reply[1] = 'Y';
                reply_length = 2;
            } else if (request[1] == 'K') {
                reply_length = handle_sector_crc();
            } else if (request[1] == 'Z') {
                reply_length = handle_packed_read();
            } else if ((request[1] == 't') && cable_link_cli) {
                reply_length = cable_link_cli(request, reply, CABLE_LINK_BUFFER_SIZE); // the command line (app/cli.c)
            } else {
                reply[0] = '-';
                reply_length = 1;
            }
            break;
        default:
            reply[0] = '-';
            reply_length = 1;
            break;
    }

    uart0_write((const uint8_t *)reply, reply_length);
    (void)from_monitor;
    used_ms = systime_get_ms();
    used = true;
    if (speed_asked) {
        uart0_set_divisor(speed_asked);
        speed_asked = 0;
        fast = true;
        fast_confirmed = false;
        fast_since = systime_get_ms();
    }

    request_length = 0;
    handling = false;
}

// The cable used lately (the auto power off, the keypad lock: idle.c, lock_screen.c)
bool cable_link_used_within(uint32_t ms)
{
    return handling || (used && ((systime_get_ms() - used_ms) < ms));
}

bool cable_link_is_busy(void)
{
    uint32_t psr = irq_save();
    if (ptt_busy && systime_get_ms() - ptt_busy_at >= CPS_LINK_BUSY_MS) {
        ptt_busy = false; // only a new cable request can arm this window again
    }
    bool busy = ptt_busy;
    irq_restore(psr);
    return busy;
}

static void cable_link_task(void *arg)
{
    (void)arg;

    for (;;) {
        speed_check();
        if (request_length == 0) {
            // until a byte comes; at a faster speed, now and then too (back to 115200 when quiet)
            ulTaskNotifyTake(pdTRUE, fast ? pdMS_TO_TICKS(250) : portMAX_DELAY);
        } else {
            cable_link_handle_pending(false);
            if (update_asked) {
                update();
            }
            if (restart_asked) {
                vTaskDelay(pdMS_TO_TICKS(CPS_RESTART_DELAY_MS));
                restart();
            }
            if (request_length != 0) {
                ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(CPS_REQUEST_IDLE_MS)); // the rest, or the silence that ends it
            }
        }
    }
}

void cable_link_init(void)
{
    task_handle = xTaskCreateStatic(cable_link_task, "cable", sizeof(task_stack) / sizeof(task_stack[0]), NULL,
                                    CABLE_LINK_TASK_PRIORITY, task_stack, &task_tcb);
    uart0_init(115200, rx_byte);
}
