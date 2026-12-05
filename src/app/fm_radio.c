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
 * OpenDMR, screen: the FM broadcast radio (uiFMRadio.c, docs/manual fm-radio.png): a card with the frequency
 * large and the RDS station name, the signal (dBm, estimated, and the S meter's bar), the 87 - 108 MHz dial, the RDS
 * radio text, stereo in the status bar.
 *
 *   rotary, LEFT / RIGHT: 100 kHz steps; # / *: seek up / down; digits: a frequency (999 is 99.9 MHz, 1071 107.1 MHz);
 *   left key: squelch on / off (muted when the receiver finds no station); right key, SK1 or PTT: back (the receiver
 *   off). The frequency and the squelch are saved (CUSTOM_DATA_TYPE_FM_STATE; the main firmware kept them until
 *   power off only) when the screen is left and at power off. So is "playing": switched off on this screen, the
 *   radio starts on it again (fm_radio_was_playing()).
 *
 * The channel first (#135): a call on it (the squelch and tone open; on a digital channel any signal, which isn't
 * received while the radio plays) takes the radio home, the receiver paused (muted, still tuned); once the channel is
 * quiet (RADIO_QUIET_MS) the radio comes back. A key or the rotary in between, or another screen, switches it off.
 * Busy already when the radio starts (a squelch always open) is no call: the radio stays.
 *
 * The receiver is services/fm_broadcast.c (drivers/rda5807.c). Its status and RDS are read on the
 * screen's timer: the RDS group comes every 88 ms (read every 20 ms, none lost), the status is enough every 300 ms.
 */

#include <stdio.h>
#include <string.h>
#include "util.h"
#include "widgets.h"
#include "paint.h"
#include "draw.h"
#include "fonts.h"
#include "battery.h"
#include "datetime.h"
#include "fm_broadcast.h"
#include "custom_data.h"
#include "power.h"
#include "list_screen.h"
#include "fm_radio.h"
#include "radio.h"
#include "sound.h"

#define POLL_MS          20 // RDS: a group every 88 ms, the chip keeps the last one only
#define STATUS_EVERY     15 // polls: the status every 300 ms
// Layout (the dial the main part): the frequency top left with MHz, the RDS station name (or "seeking") under it; the
// signal top right (dBm, five bars); the dial across the middle; the RDS radio text under it; the hint at the bottom
#define FREQ_X           (WIDGET_SAFE + 4)
#define FREQ_BASELINE    84 // the digits' baseline (Saira 40: their ink 28 rows over it)
#define NAME_Y           92 // the station name's line top
#define CURSOR_ROWS      3  // the place of the next digit typed, under the baseline
#define SIGNAL_Y         44 // the signal: "-53 dBm", the bars under it
#define SIGNAL_BARS      5
#define SIGNAL_BAR_W     4
#define SIGNAL_BAR_GAP   3
#define SIGNAL_BARS_Y    86 // their bottom
#define DIAL_Y           148 // dial: the needle and ticks over its line (DIAL_Y + 14), labels below
#define TEXT_Y           196 // RDS radio text
#define TEXT_LINES       2
#define HINT_Y           246
#define DIGITS_MAX       4
#define DIAL_MAJOR_EVERY 4 // MHz between labelled ticks
// The receiver's RSSI (dBuV, uncalibrated) as dBm into 50 ohms (0 dBm is 107 dBuV): an estimate, on the S meter's bar
// (s_meter_set_signal()); measured here: -87 dBm on an empty channel, -42 dBm on a strong local station
#define DBUV_TO_DBM    107

// The broadcast frequency ("98.1"): Saira as the radio's other frequencies, all large (one decimal only)
static const freq_style_t FREQ_STYLE_FM = {&font_saira40_semibold, NULL, 0};

#define FM_STATE_VERSION 1

static uint16_t frequency = 999; // 100 kHz units
static bool squelch = false;

// What is saved, and as last read or written
static struct {
    uint16_t version;
    uint16_t frequency;
    uint8_t squelch;
    uint8_t playing; // this screen was on: switched off here
    uint8_t unused[2];
} saved;
static bool saved_read = false;
static bool playing = false;
static bool interrupted = false;           // home for a call, back once the channel is quiet
static const ui_screen_t *call_screen;     // the screen the call went to
static bool heard = false;                 // the channel's audio when last looked

static void load(void)
{
    if (saved_read) {
        return;
    }
    saved_read = true;
    if (custom_data_read(CUSTOM_DATA_TYPE_FM_STATE, (uint8_t *)&saved, sizeof(saved)) &&
        (saved.version == FM_STATE_VERSION) &&
        (saved.frequency >= FM_BROADCAST_FREQ_MIN) && (saved.frequency <= FM_BROADCAST_FREQ_MAX)) {
        frequency = saved.frequency;
        squelch = (saved.squelch != 0);
    }
}

static bool unsaved(void)
{
    return (saved.version != FM_STATE_VERSION) || (saved.frequency != frequency) || ((saved.squelch != 0) != squelch) ||
           ((saved.playing != 0) != playing);
}

static void save(void)
{
    if (!unsaved()) {
        return;
    }
    saved.version = FM_STATE_VERSION;
    saved.frequency = frequency;
    saved.squelch = squelch;
    saved.playing = playing;
    custom_data_write(CUSTOM_DATA_TYPE_FM_STATE, (const uint8_t *)&saved, sizeof(saved));
}

bool fm_radio_was_playing(void)
{
    load();
    return (saved.version == FM_STATE_VERSION) && (saved.playing != 0);
}
static char digits[DIGITS_MAX + 1];
static int digit_count = 0;
static int polls = 0;
static fm_broadcast_status_t status;

// Reads the receiver; true when something shown changed
static bool update(void)
{
    fm_broadcast_status_t now;
    bool changed;

    fm_broadcast_get_status(&now);
    changed = (memcmp(&now, &status, sizeof(now)) != 0);
    status = now;
    frequency = status.frequency;
    fm_broadcast_mute(squelch && (status.seeking || !status.station));
    return changed;
}

static void tune(uint16_t to)
{
    digit_count = 0;
    fm_broadcast_tune(to);
}

// The digits typed so far as a frequency: 3 digits (87.0 - 99.9 MHz) or 4 starting with 1 (100.0 - 108.0 MHz);
// 0 while not complete
static uint16_t entered_frequency(void)
{
    int value = 0;

    if (digit_count < ((digits[0] == '1') ? 4 : 3)) {
        return 0;
    }
    for (int i = 0; i < digit_count; i++) {
        value = (value * 10) + (digits[i] - '0');
    }
    return (uint16_t)value;
}

static void enter_digit(int digit)
{
    uint16_t entered;

    if ((digit_count == 0) && (digit != 8) && (digit != 9) && (digit != 1)) {
        ui_key_beep(SOUND_ERROR); // a frequency starts with 8, 9 or 1
        return;
    }
    digits[digit_count++] = (char)('0' + digit);
    digits[digit_count] = '\0';
    entered = entered_frequency();
    if (entered != 0) {
        digit_count = 0;
        if ((entered >= FM_BROADCAST_FREQ_MIN) && (entered <= FM_BROADCAST_FREQ_MAX)) {
            tune(entered);
        } else {
            ui_key_beep(SOUND_ERROR);
        }
    }
}

// Pushed (its state 0) or back on top (the receiver was stopped when it was covered, paused for a call)
static void enter(void *arg)
{
    int32_t *started = ui_state();

    (void)arg;
    if (*started == 0) {
        *started = 1;
        digit_count = 0;
    }
    polls = 0;
    load();
    interrupted = false;
    heard = radio_channel_busy(); // busy already (a squelch always open): no call
    if (fm_broadcast_is_on()) {
        fm_broadcast_pause(false); // back after a call
    } else if (!fm_broadcast_start(frequency)) {
        sound_play(SOUND_ERROR); // no receiver
        ui_pop();
        return;
    }
    playing = true;
    save();
    power_off_save_register(save); // the last frequency, and "playing", kept when switched off here
    update();
    ui_timer_start(POLL_MS);
}

// The receiver off, saved as not playing
static void stop(void)
{
    interrupted = false;
    fm_broadcast_stop();
    playing = false;
    save();
}

// Popped, home, or covered: stopped; home for a call: paused
static void leave(void)
{
    if (interrupted) {
        fm_broadcast_pause(true);
    } else {
        stop();
    }
}

bool fm_radio_hook(const ui_event_t *ev)
{
    bool now = radio_channel_busy();
    bool call = now && !heard; // a squelch always open: no call
    const ui_screen_t *top = ui_top_screen();

    heard = now;
    if (top == &fm_radio_screen) {
        if (call) {
            interrupted = true;
            ui_home(); // leave(): paused
            call_screen = ui_top_screen();
        }
    } else if (interrupted) {
        if ((top != call_screen) || (ev->type == UI_EVENT_KEY_PRESS) || (ev->type == UI_EVENT_ROTARY)) {
            stop(); // the channel taken (the PTT too), or another screen (a lock screen ...): the radio not back
        } else if (radio_channel_quiet()) {
            ui_push(&fm_radio_screen, NULL);
        }
    }
    return false;
}

static bool handle(const ui_event_t *ev)
{
    bool press = (ev->type == UI_EVENT_KEY_PRESS) || (ev->type == UI_EVENT_KEY_REPEAT);

    switch (ev->type) {
        case UI_EVENT_TIMER: {
            bool changed = fm_broadcast_poll_rds();

            if (++polls >= STATUS_EVERY) {
                polls = 0;
                changed |= update();
            }
            ui_timer_start(POLL_MS);
            return changed;
        }
        case UI_EVENT_DATA:
            return true; // battery, time
        case UI_EVENT_ROTARY:
            tune(frequency + ev->steps);
            break;
        case UI_EVENT_KEY_LONG:
            if (ev->key == UI_KEY_RED) {
                ui_home();
            }
            return false;
        case UI_EVENT_KEY_RELEASE:
            if ((ev->key == UI_KEY_SK1) && !ev->long_press) {
                ui_pop();
            } else if ((ev->key == UI_KEY_RED) && !ev->long_press) {
                if (digit_count > 0) {
                    digit_count = 0;
                    return true;
                }
                ui_pop();
            }
            return false;
        default:
            if (!press) {
                return false;
            }
            if (ev->key == UI_KEY_PTT) {
                ui_pop();
                return false;
            } else if ((ev->key == UI_KEY_GREEN) && (ev->type == UI_EVENT_KEY_PRESS)) {
                squelch = !squelch;
            } else if ((ev->key == UI_KEY_LEFT) || (ev->key == UI_KEY_RIGHT)) {
                tune(frequency + ((ev->key == UI_KEY_RIGHT) ? 1 : -1));
            } else if (((ev->key == UI_KEY_HASH) || (ev->key == UI_KEY_STAR)) && (ev->type == UI_EVENT_KEY_PRESS)) {
                digit_count = 0;
                fm_broadcast_seek(ev->key == UI_KEY_HASH);
            } else if ((ui_key_digit(ev->key) >= 0) && (ev->type == UI_EVENT_KEY_PRESS)) {
                enter_digit(ui_key_digit(ev->key));
            } else {
                return false;
            }
            break;
    }
    update();
    return true;
}

// Text on up to TEXT_LINES lines between the safe margins, broken at spaces when it can
static void draw_wrapped(int32_t y, const char *text_in, const font_t *font, theme_colour_t colour)
{
    const int32_t width = FB_WIDTH - (2 * WIDGET_SAFE);
    char line[FM_BROADCAST_RDS_TEXT + 1];

    for (int l = 0; (l < TEXT_LINES) && (*text_in != '\0'); l++) {
        int length = 0;
        int last_space = -1;

        while ((text_in[length] != '\0') && (length < FM_BROADCAST_RDS_TEXT)) {
            memcpy(line, text_in, length + 1);
            line[length + 1] = '\0';
            if (font_text_width(font, line) > width) {
                break;
            }
            if (text_in[length] == ' ') {
                last_space = length;
            }
            length++;
        }
        if ((text_in[length] != '\0') && (last_space > 0)) {
            length = last_space + 1;
        }
        memcpy(line, text_in, length);
        line[length] = '\0';
        draw_text(WIDGET_SAFE, y + (l * font->line_height), line, font, FONT_ALIGN_LEFT, colour);
        text_in += length;
        while (*text_in == ' ') {
            text_in++;
        }
    }
}

// A scale: a tick each half MHz on a faint line, longer each MHz, longest each 4 MHz with its label, the needle at the
// frequency in the accent colour
static void draw_dial(uint16_t at)
{
    const int32_t x0 = WIDGET_SAFE + 8; // the end labels' halves inside the safe margins
    const int32_t width = FB_WIDTH - (2 * WIDGET_SAFE) - 16;
    const int32_t span = FM_BROADCAST_FREQ_MAX - FM_BROADCAST_FREQ_MIN;
    const int32_t line_y = DIAL_Y + 14;

    separator_draw(x0, line_y, width);
    for (int32_t f = FM_BROADCAST_FREQ_MIN; f <= FM_BROADCAST_FREQ_MAX; f += 5) { // 100 kHz units: each 0.5 MHz
        int32_t x = x0 + (((f - FM_BROADCAST_FREQ_MIN) * width) / span);
        bool mhz = ((f % 10) == 0);
        bool major = mhz && ((((f / 10) - 88) % DIAL_MAJOR_EVERY) == 0);
        int32_t h = major ? 12 : (mhz ? 7 : 4);

        draw_fill_rect(x, line_y - h, 1, h, (major ? THEME_COLOUR_TEXT_LABEL : THEME_COLOUR_TEXT_DIM));
        if (major) {
            char label[4];

            snprintf(label, sizeof(label), "%d", (int)(f / 10));
            draw_text(x, line_y + 4, label, &font_roboto12, FONT_ALIGN_CENTER, THEME_COLOUR_TEXT_LABEL);
        }
    }
    paint_round_rect(x0 + ((((int32_t)at - FM_BROADCAST_FREQ_MIN) * width) / span) - 2, line_y - 24, 4, 26, 2,
                     theme_colour(THEME_COLOUR_ACCENT), FB_ALPHA_OPAQUE);
}

// Top right: "-62 dBm", five bars under it lit as the S meter reads (S1 at -121 dBm, S9 at -73 dBm: a bar each two
// S units; over S9 all of them), lit in the receive colour (green)
static void draw_signal(void)
{
    char reading[12];
    const int32_t dbm = (int32_t)status.rssi - DBUV_TO_DBM;
    const int32_t right = FB_WIDTH - WIDGET_SAFE - 4;
    s_meter_data_t meter = {.active = true};
    int lit;

    s_meter_set_signal(&meter, dbm);
    lit = (meter.over_s9 > 0) ? SIGNAL_BARS : ((meter.s_units + 1) / 2);
    snprintf(reading, sizeof(reading), "%ld dBm", (long)dbm);
    draw_text(right, SIGNAL_Y, reading, &font_roboto14, FONT_ALIGN_RIGHT, THEME_COLOUR_TEXT_LABEL);
    for (int i = 0; i < SIGNAL_BARS; i++) {
        int32_t h = 8 + (i * 4);
        int32_t x = right - ((SIGNAL_BARS - i) * (SIGNAL_BAR_W + SIGNAL_BAR_GAP)) + SIGNAL_BAR_GAP;

        level_bar_draw_vertical(x, SIGNAL_BARS_Y - h, SIGNAL_BAR_W, h, (i < lit) ? 100 : 0, THEME_COLOUR_RX);
    }
}

// Top left: the frequency (or the digits being typed, the place of the next one underlined) with MHz, the RDS station
// name or "seeking" under it
static void draw_frequency(void)
{
    const freq_style_t *style = &FREQ_STYLE_FM;
    const int32_t y = FREQ_BASELINE - style->large->ascent; // the digits' line top
    char buffer[16];
    int32_t x;

    if (digit_count > 0) {
        x = freq_text_draw(FREQ_X, y, digits, style, THEME_COLOUR_ACCENT);
        draw_fill_rect(x + 2, FREQ_BASELINE + 3, font_text_width(style->large, "0") - 4, CURSOR_ROWS,
                       THEME_COLOUR_ACCENT);
    } else {
        snprintf(buffer, sizeof(buffer), "%d.%d", status.frequency / 10, status.frequency % 10);
        x = freq_text_draw(FREQ_X, y, buffer, style, THEME_COLOUR_TEXT);
        draw_text(x + 6, FREQ_BASELINE - font_roboto20.ascent, "MHz", &font_roboto20, FONT_ALIGN_LEFT,
                  THEME_COLOUR_TEXT_LABEL);
    }

    if (status.seeking) {
        draw_text(FREQ_X, NAME_Y, text(TEXT_UI_SEEKING), &font_roboto20, FONT_ALIGN_LEFT, THEME_COLOUR_WARNING);
    } else if (fm_broadcast_rds_name()[0] != '\0') {
        draw_text(FREQ_X, NAME_Y, fm_broadcast_rds_name(), &font_roboto20, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT_LABEL);
    }
}

static void draw(void)
{
    char buffer[48];
    bars_status_t bar = {0};

    bar.state = (status.station ? BARS_RECEIVING : BARS_IDLE);
    // no mode on the status bar: the page is the FM radio's (its stereo icon only)
    bar.has_icon = status.stereo;
    bar.icon = ICONS_STEREO;
    bars_draw_status(&bar);

    draw_frequency();
    draw_signal();
    draw_dial(status.frequency);
    draw_wrapped(TEXT_Y, fm_broadcast_rds_text(), &font_roboto17, THEME_COLOUR_TEXT_SECOND);
    draw_text(FB_WIDTH - WIDGET_SAFE - 4, HINT_Y, text(TEXT_UI_FM_HINT), &font_roboto17, FONT_ALIGN_RIGHT,
              THEME_COLOUR_TEXT_DIM);

    snprintf(buffer, sizeof(buffer), "%s %s", text(TEXT_SQUELCH), text(squelch ? TEXT_ON : TEXT_OFF));
    bars_draw_keys(buffer, text(TEXT_UI_BACK));
}

const ui_screen_t fm_radio_screen = {
    .enter = enter,
    .leave = leave,
    .handle = handle,
    .draw = draw,
};
