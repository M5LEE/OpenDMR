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
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * OpenDMR, the cable command line's commands of the radio (cli.h, docs/cli.md): APRS, text messages, a
 * test data burst; the state groups "radio" and "aprs".
 */

#include <stdio.h>
#include <string.h>
#include "codeplug.h"
#include "radio.h"
#include "radio_hooks.h"
#include "trx.h"
#include "scan.h"
#include "extra_options.h"
#include "aprs.h"
#include "aprs_dmr.h"
#include "sms.h"
#include "dmr.h"
#include "systime.h"
#include "cli.h"

/* ---- The state ---- */

// "radio": receiving, transmitting, the radio task's state, the signal, the scan lockouts, the RF chip
static void state_radio(cli_out_t *out)
{
    uint16_t rf_id;
    uint16_t rf_3d;

    cli_put(out, "receiving", "%d", radio_is_receiving() ? 1 : 0);
    cli_put(out, "transmitting", "%d", radio_is_transmitting() ? 1 : 0);
    cli_put(out, "radio", "%s", radio_state_name());
    cli_put(out, "dbm", "%d", radio_signal_dbm());
    cli_put(out, "signal", "%u", (unsigned)radio_signal_raw()); // FD6818 0x67 bits 8:0 halved, the last reading
    cli_put(out, "noise", "%u", (unsigned)radio_noise());       // FD6818 0x65, the last reading
    cli_put(out, "lockouts", "%u,%u,%d", (unsigned)scan_skipped_channels.count,
             (unsigned)scan_skipped_frequencies.count, scan_skip_count()); // temp channels, temp and saved frequencies
    trx_start_ids(&rf_id, &rf_3d);
    cli_put(out, "rf_lock", "%d", trx_locked() ? 1 : 0); // 0: the synthesizer didn't lock at power on, no transmitting
    cli_put(out, "rf_chip", "%04x,%04x", (unsigned)rf_id, (unsigned)rf_3d); // FD6818 0x00 and 0x3D at start
    cli_put(out, "rf_name", "%s", trx_chip_name() ? trx_chip_name() : "?");
    cli_put(out, "rf_on_air", "%d", radio_rf_on_air() ? 1 : 0);
}

// "aprs": where positions go, the gateway, the beacon's flags and position
static void state_aprs(cli_out_t *out)
{
    uint32_t flags;
    int32_t lat;
    int32_t lon;

    cli_put(out, "aprs_via", "%u", (unsigned)extra_options_aprs_via());
    cli_put(out, "aprs_gateway", "%u", (unsigned)extra_options_aprs_dmr_gateway());
    aprs_debug_status(&flags, &lat, &lon);
    cli_put(out, "aprs_flags", "%lu", (unsigned long)flags);
    cli_put(out, "aprs_lat", "%ld", (long)lat);
    cli_put(out, "aprs_lon", "%ld", (long)lon);
}

// "sms": the DMR text messages' format (dmr_sms.h DMR_SMS_x), to read before a test changes it
static void state_sms(cli_out_t *out)
{
    cli_put(out, "sms_format", "%u", (unsigned)sms_dmr_format());
}

const cli_state_t cli_radio_states[] = {
    {"radio", state_radio},
    {"aprs", state_aprs},
    {"sms", state_sms},
    {NULL, NULL},
};

/* ---- A test data burst: the radio task's data path without the DMR engine ("sent" for ms, or failing at once; the
   LED and the transmitting state as a real one, no RF) ---- */

static uint32_t test_data_ms;
static uint32_t test_data_at;
static bool test_data_fail;

static bool test_data_start(void)
{
    test_data_at = systime_get_ms();
    return true;
}

static bool test_data_sending(void)
{
    return (systime_get_ms() - test_data_at) < test_data_ms;
}

static bool test_data_failed(void)
{
    return test_data_fail;
}

static void test_data_cancel(void)
{
}

static const radio_data_t TEST_DATA = {test_data_start, test_data_sending, test_data_failed, test_data_cancel};

static void reply_accepted(cli_out_t *out, bool ok)
{
    if (ok) {
        cli_ok(out);
    } else {
        cli_error(out, "refused"); // busy, or not on such a channel
    }
}

// data MS [fail]
static void run_data(cli_args_t *args, cli_out_t *out)
{
    int32_t ms;

    if ((args->count < 1) || (args->count > 2) || ((args->count == 2) && (strcmp(args->word[1], "fail") != 0))) {
        cli_error(out, "args");
        return;
    }
    if (!cli_number(out, args->word[0], 1, 60000, &ms)) {
        return;
    }
    test_data_ms = (uint32_t)ms;
    test_data_fail = (args->count == 2);
    reply_accepted(out, radio_data_send(&TEST_DATA) != 0);
}

/* ---- APRS ---- */

static const uint8_t TEST_FRAME[50] = {[0 ... 49] = 0x7E}; // a test beacon: 400 bits of HDLC flags at 1200 baud

// aprs beacon [FREQ [frame]]: on the channel, or on FREQ (10 Hz), as aprs.c sends one; "frame": a whole APRS frame
// (aprs_test_frame()) instead of the flags, for the receiver's tests
static void run_aprs_beacon(cli_args_t *args, cli_out_t *out)
{
    int32_t frequency = 0;
    bool frame = (args->count == 2) && (strcmp(args->word[1], "frame") == 0);

    if ((args->count > 2) || ((args->count == 2) && !frame)) {
        cli_error(out, "args");
        return;
    }
    if ((args->count >= 1) && !cli_number(out, args->word[0], 0, 0x7FFFFFFF, &frequency)) {
        return;
    }
    if (frame) {
        const uint8_t *bits;
        uint16_t count = aprs_test_frame(&bits);

        reply_accepted(out, radio_aprs_send(bits, count, false, (uint32_t)frequency) != 0);
        return;
    }
    reply_accepted(out, radio_aprs_send(TEST_FRAME, 400, false, (uint32_t)frequency) != 0);
}

// aprs position: an APRS-over-DMR position report on the channel now (the fixed position, to the gateway)
static void run_aprs_position(cli_args_t *args, cli_out_t *out)
{
    uint32_t flags;
    int32_t lat;
    int32_t lon;

    (void)args;
    aprs_debug_status(&flags, &lat, &lon);
    reply_accepted(out, dmr_aprs_send_position(lat, lon, APRS_DMR_SPEED_UNKNOWN, APRS_DMR_COURSE_UNKNOWN,
                                               extra_options_aprs_dmr_gateway(), codeplug_get_dmr_id()));
}

// aprs gateway ID: the APRS-over-DMR gateway's DMR ID (the firmware's own flash block)
static void run_aprs_gateway(cli_args_t *args, cli_out_t *out)
{
    int32_t id;

    if (args->count != 1) {
        cli_error(out, "args");
        return;
    }
    if (cli_number(out, args->word[0], 1, 0xFFFFFF, &id)) {
        extra_options_set_aprs_dmr_gateway((uint32_t)id);
        cli_ok(out);
    }
}

// aprs via afsk|dmr|both
static void run_aprs_via(cli_args_t *args, cli_out_t *out)
{
    static const char *const VIA[] = {"afsk", "dmr", "both"};

    for (uint8_t v = 0; (args->count == 1) && (v < 3); v++) {
        if (strcmp(args->word[0], VIA[v]) == 0) {
            extra_options_set_aprs_via(v);
            cli_ok(out);
            return;
        }
    }
    cli_error(out, "args");
}

// aprs rx on|off: the APRS receiver on any FM channel (on) or only where the channel's configuration wants it (off);
// in RAM (radio.h radio_aprs_receive())
static void run_aprs_rx(cli_args_t *args, cli_out_t *out)
{
    bool on = (args->count == 1) && (strcmp(args->word[0], "on") == 0);

    if ((args->count != 1) || (!on && (strcmp(args->word[0], "off") != 0))) {
        cli_error(out, "args");
        return;
    }
    radio_aprs_receive(RADIO_APRS_RX_CABLE, on);
    cli_ok(out);
}

/* ---- Text messages ---- */

// sms format N: the DMR text messages' format (dmr_sms.h DMR_SMS_x)
static void run_sms_format(cli_args_t *args, cli_out_t *out)
{
    int32_t format;

    if (args->count != 1) {
        cli_error(out, "args");
        return;
    }
    if (cli_number(out, args->word[0], 0, 255, &format)) {
        sms_set_dmr_format((uint8_t)format);
        reply_accepted(out, sms_dmr_format() == format);
    }
}

// sms send ID group|private TEXT...: a text message (UTF-8) on the channel now
static void run_sms_send(cli_args_t *args, cli_out_t *out)
{
    char text[200];
    int32_t id;
    size_t n = 0;

    if ((args->count < 3) || ((strcmp(args->word[1], "group") != 0) && (strcmp(args->word[1], "private") != 0))) {
        cli_error(out, "args");
        return;
    }
    if (!cli_number(out, args->word[0], 1, 0xFFFFFF, &id)) {
        return;
    }
    text[0] = '\0';
    for (int i = 2; i < args->count; i++) { // the words again with a space between
        n += (size_t)snprintf(&text[n], sizeof(text) - n, "%s%s", (i > 2) ? " " : "", args->word[i]);
        if (n >= sizeof(text)) {
            break;
        }
    }
    reply_accepted(out, sms_send((uint32_t)id, strcmp(args->word[1], "group") == 0, "", text));
}

const cli_command_t cli_radio_commands[] = {
    {"aprs beacon", "", run_aprs_beacon},
    {"aprs position", "", run_aprs_position},
    {"aprs gateway", "", run_aprs_gateway},
    {"aprs via", "", run_aprs_via},
    {"aprs rx", "", run_aprs_rx},
    {"sms format", "", run_sms_format},
    {"sms send", "", run_sms_send},
    {"data", "", run_data},
    {NULL, NULL, NULL},
};
