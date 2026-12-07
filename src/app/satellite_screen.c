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
 * OpenDMR, screen: the amateur satellites (menuSatelliteScreen.c, DM-32 drawing; docs/manual
 * satellites.png). The predictions are services/satellite.c, from the keps in the codeplug and the location of the
 * settings.
 *
 *   - the coming passes of all the satellites in time order (two-line rows): UP / DOWN move, the left key opens one;
 *   - a pass: polar track (done solid, to come dotted), the satellite now, azimuth / elevation / maximum, the Doppler
 *     corrected frequencies of one kind (the left key: voice, APRS, other); * shows the passes of the satellite;
 *   - the passes of the satellite, one at a time (UP / DOWN, LEFT / RIGHT, the rotary); * back to the pass.
 *   The right key goes back to the list, from the list out (held: home).
 *
 * Before: the clock and the location must be set (TODO: the main firmware opens the radio information on its location
 * or date page; here a message says what is missing), and the keps loaded by the CPS.
 * The pass screen tunes the radio (calculateActiveSatelliteData()): FM 25 kHz on the corrected frequencies of the kind
 * shown, the satellite's CTCSS, the receive frequency set again when it is 500 Hz off (not while an APRS beacon is on
 * its way); the PTT transmits on the transmit frequency of that moment; on the APRS frequencies it sends a beacon
 * instead, with the APRS configuration named as the satellite (#55, as OpenGD77). The knob and LEFT / RIGHT change the squelch, shown a moment. Leaving the screen,
 * the home screen tunes its channel again. Left: the pass alarm (SK2 + left key) and its beeps.
 */

#include <stdio.h>
#include <string.h>
#include "util.h"
#include "widgets.h"
#include "frame_values.h"
#include "draw.h"
#include "fonts.h"
#include "battery.h"
#include "datetime.h"
#include "satellite.h"
#include "gps_screen.h"
#include "list_screen.h"
#include "satellite_screen.h"
#include "radio.h"
#include "tx_screen.h"
#include "aprs.h"
#include "systime.h"

#define PREDICT_MS     10   // a prediction step each, while predicting
#define PREDICT_BUDGET 100  // positions a step
#define REFRESH_MS     1000 // then: the countdowns, the passes that end
#define PROGRESS_X     (WIDGET_SAFE + 6) // under the text of list_view_draw_text()
#define PROGRESS_Y     88
#define PROGRESS_H     10
#define POLAR_CX       66
#define POLAR_CY       140
#define POLAR_R        54
#define TRACK_STEP_S   20
#define LOOK_X         132
#define SIGNAL_W       8   // the signal bar beside the look (azimuth, elevation, maximum), for the antenna (#348)
#define SIGNAL_X       (FB_WIDTH - WIDGET_SAFE - SIGNAL_W)
#define SIGNAL_Y       92
#define SIGNAL_H       78
#define FREQ_CARD_Y    200 // RX and TX on slim cards, as the channel screen's
#define FREQ_CARD_H    24
#define FREQ_CARD_GAP  4
#define FREQ_IN_X      (WIDGET_SAFE + CARD_EDGE + 8) // the text in a card, after its colour edge
#define FREQ_LABEL_W   26                            // the frequency after "RX" / "TX"
#define CHIPS_Y        256 // the tone, the squelch
#define ENTRIES_MAX    (SATELLITE_MAX * SATELLITE_PASSES)
#define RETUNE_10HZ    50   // the receive frequency set again when this much off (500 Hz)
#define SQL_DEFAULT    10   // the main firmware's satellite channel
#define SQL_MIN        1
#define SQL_MAX        21
#define SQL_SHOWN_MS   2000
#define FLAG4_WIDE     0x02
#define FLAG4_RX_ONLY  0x04

typedef enum {
    VIEW_LIST,
    VIEW_PASS,
    VIEW_PASSES
} view_t;

typedef struct {
    uint8_t sat;
    uint8_t pass;
} entry_t;

static bool has_clock;
static bool has_location;
static bool predicted;
static int predicted_shown;
static view_t view;
static int selected; // in the list
static int sat;      // the pass and passes views
static uint32_t pass_aos;
static satellite_freq_kind_t freq_kind;
static entry_t entries[ENTRIES_MAX]; // the list in time order
static int entry_count;
static codeplug_channel_t channel;   // the satellite's, tuned on the pass screen
static bool tuned = false;           // since then the radio is on it (radio_channel()) until the screen is left
static bool sat_aprs = false;        // an APRS configuration named as the satellite: the APRS receiver on when tuned
static codeplug_aprs_config_t sat_config; // that configuration (read only to find it; not on the UI task's stack)
static uint8_t sql = SQL_DEFAULT;
static uint32_t sql_shown_until = 0;

static void tune(bool force);

static int32_t local_offset(void)
{
    return (int32_t)(datetime_shown() - datetime_now());
}

static void format_hhmm(char *buffer, size_t size, uint32_t utc)
{
    datetime_fields_t t;

    datetime_to_fields(utc + local_offset(), &t);
    snprintf(buffer, size, "%02u:%02u", t.hour, t.minute);
}

// m:ss, or h:mm:ss over an hour
static void format_duration(char *buffer, size_t size, int32_t seconds)
{
    seconds = MAX(seconds, 0);
    if (seconds >= 3600) {
        snprintf(buffer, size, "%d:%02d:%02d", (int)(seconds / 3600), (int)((seconds / 60) % 60), (int)(seconds % 60));
    } else {
        snprintf(buffer, size, "%d:%02d", (int)(seconds / 60), (int)(seconds % 60));
    }
}

// The passes of all the satellites in time order
static void build_entries(void)
{
    entry_count = 0;
    for (int s = 0; s < satellite_count(); s++) {
        for (int p = 0; p < satellite_pass_count(s); p++) {
            uint32_t aos = satellite_pass(s, p)->aos;
            int at = entry_count++;

            while ((at > 0) && (satellite_pass(entries[at - 1].sat, entries[at - 1].pass)->aos > aos)) {
                entries[at] = entries[at - 1];
                at--;
            }
            entries[at].sat = (uint8_t)s;
            entries[at].pass = (uint8_t)p;
        }
    }
    if (selected >= entry_count) {
        selected = MAX(entry_count - 1, 0);
    }
}

// The pass shown in the pass views: found again by its start (the passes that ended were dropped); -1: none
static int shown_pass(void)
{
    for (int p = 0; p < satellite_pass_count(sat); p++) {
        if (satellite_pass(sat, p)->aos == pass_aos) {
            return p;
        }
    }
    return (satellite_pass_count(sat) > 0) ? 0 : -1;
}

static void enter(void *arg)
{
    int32_t *started = ui_state();

    (void)arg;
    if (*started == 0) {
        *started = 1;
        tuned = false; // the radio on the home screen's channel until a pass is opened
        sat_aprs = false;
        view = VIEW_LIST;
        selected = 0;
        freq_kind = SATELLITE_FREQ_VOICE;
        has_clock = datetime_is_valid();
        has_location = satellite_set_observer_from_settings();
        predicted = false;
        predicted_shown = 0;
        if (has_clock && has_location && (satellite_load() > 0)) {
            satellite_predict_start(datetime_now());
            predicted = satellite_predict_step(datetime_now(), 0); // kept from the last visit: the list at once
            predicted_shown = satellite_predicted_count();
        }
    }
    if (has_clock && has_location && (satellite_count() > 0)) {
        ui_timer_start(predicted ? REFRESH_MS : PREDICT_MS);
    }
    radio_aprs_receive(RADIO_APRS_RX_SATELLITE, tuned && sat_aprs); // back on top: as it was
}

// Popped or covered: the radio no longer on the satellite's channel
static void leave(void)
{
    radio_aprs_receive(RADIO_APRS_RX_SATELLITE, false);
}

static bool timer(void)
{
    bool was = predicted;

    predicted = satellite_predict_step(datetime_now(), PREDICT_BUDGET);
    if (!predicted && was) {
        predicted = true; // a satellite predicted further after a pass ended: the list stays
    }
    ui_timer_start(predicted ? REFRESH_MS : PREDICT_MS);
    if (predicted && (view == VIEW_PASS)) {
        tune(false);
    }
    if (!predicted) {
        int done = satellite_predicted_count();
        bool changed = (done != predicted_shown);

        predicted_shown = done;
        return changed;
    }
    return true;
}

// The channel of the screen (ui_screen_t.channel): the satellite's once a pass was opened, else the home screen's
static const codeplug_channel_t *radio_channel(void)
{
    return tuned ? &channel : UI_CHANNEL_UNDER;
}

// The radio on the corrected frequencies of the kind shown (calculateActiveSatelliteData()); force: set again even
// when it is close (a new kind, the squelch, the PTT: the exact transmit frequency)
static void tune(bool force)
{
    satellite_look_t look;
    const satellite_freq_t *nominal = satellite_freq(sat, freq_kind);
    uint32_t rx;
    uint32_t tx;

    satellite_look(sat, datetime_now(), &look);
    rx = look.rx_hz[freq_kind] / 10;
    tx = look.tx_hz[freq_kind] / 10;
    if (rx == 0) {
        return;
    }
    if (tuned && !force && ((int32_t)(rx - channel.rx_freq) <= RETUNE_10HZ) &&
        ((int32_t)(channel.rx_freq - rx) <= RETUNE_10HZ)) {
        return;
    }
    // An APRS beacon on its way: a new channel would make the radio give it up (a few seconds, some 100 Hz off)
    if (tuned && !force && aprs_is_sending()) {
        return;
    }
    memset(&channel, 0, sizeof(channel));
    memset(channel.name, 0xFF, sizeof(channel.name));
    channel.mode = CODEPLUG_MODE_FM;
    channel.rx_freq = rx;
    channel.tx_freq = (tx != 0) ? tx : rx;
    channel.flag4 = FLAG4_WIDE | ((tx == 0) ? FLAG4_RX_ONLY : 0);
    channel.rx_tone = CODEPLUG_CSS_NONE;
    channel.tx_tone = ((nominal->tx_ctcss != 0) && (nominal->tx_ctcss != 0xFFFF) && ((nominal->tx_ctcss & 0x8000) == 0))
                          ? nominal->tx_ctcss
                          : CODEPLUG_CSS_NONE;
    channel.sql = sql;
    channel.not_in_codeplug_flag = 0x01;
    tuned = true; // the UI task tunes it after the event (radio_channel())
    radio_aprs_receive(RADIO_APRS_RX_SATELLITE, sat_aprs);
}

static void open_selected(void)
{
    if (entry_count == 0) {
        return;
    }
    sat = entries[selected].sat;
    pass_aos = satellite_pass(sat, entries[selected].pass)->aos;
    view = VIEW_PASS;
    tuned = false;
    sat_aprs = aprs_config_find(satellite_name(sat), &sat_config) != 0;
    for (int i = 0; i < SATELLITE_FREQS; i++) { // the first kind this satellite has
        if (satellite_freq(sat, (satellite_freq_kind_t)i)->rx_hz != 0) {
            freq_kind = (satellite_freq_kind_t)i;
            break;
        }
    }
    tune(true);
}

static void next_freq_kind(void)
{
    for (int i = 0; i < SATELLITE_FREQS; i++) {
        freq_kind = (satellite_freq_kind_t)((freq_kind + 1) % SATELLITE_FREQS);
        if (satellite_freq(sat, freq_kind)->rx_hz != 0) {
            break;
        }
    }
    tune(true);
}

static void move_pass(int step)
{
    int p = shown_pass();

    if (p >= 0) {
        p = CLAMP(p + step, 0, satellite_pass_count(sat) - 1);
        pass_aos = satellite_pass(sat, p)->aos;
    }
}

static bool handle(const ui_event_t *ev)
{
    bool press = (ev->type == UI_EVENT_KEY_PRESS);
    bool step = press || (ev->type == UI_EVENT_KEY_REPEAT);

    if (ev->type == UI_EVENT_TIMER) {
        return timer();
    }
    if (ev->type == UI_EVENT_DATA) {
        return true;
    }
    if (!predicted || (view == VIEW_LIST)) {
        if (predicted && step && ((ev->key == UI_KEY_UP) || (ev->key == UI_KEY_DOWN)) && (entry_count > 0)) {
            selected = (selected + ((ev->key == UI_KEY_DOWN) ? 1 : -1) + entry_count) % entry_count;
            return true;
        }
        if (predicted && press && (ev->key == UI_KEY_GREEN)) {
            open_selected();
            return true;
        }
        list_handle_back(ev);
        return false;
    }

    // The pass views: the right key back to the list
    if ((ev->type == UI_EVENT_KEY_RELEASE) && (ev->key == UI_KEY_RED) && !ev->long_press) {
        view = VIEW_LIST;
        return true;
    }
    if ((ev->type == UI_EVENT_KEY_LONG) && (ev->key == UI_KEY_RED)) {
        ui_home();
        return false;
    }
    if (press && (ev->key == UI_KEY_STAR)) {
        view = ((view == VIEW_PASS) ? VIEW_PASSES : VIEW_PASS);
        return true;
    }
    if (view == VIEW_PASS) {
        int direction = (ev->type == UI_EVENT_ROTARY) ? ev->steps
                        : (step && (ev->key == UI_KEY_RIGHT)) ? 1
                        : (step && (ev->key == UI_KEY_LEFT))  ? -1
                                                              : 0;

        if (press && (ev->key == UI_KEY_GREEN)) {
            next_freq_kind();
            return true;
        }
        // On the APRS frequencies the PTT sends a beacon through the satellite's digipeater (#55), no voice there
        if (press && (ev->key == UI_KEY_PTT) && tuned && (freq_kind == SATELLITE_FREQ_APRS)) {
            aprs_send_satellite(satellite_name(sat));
            return false;
        }
        if (press && (ev->key == UI_KEY_PTT) && tuned) {
            tune(true); // the transmit frequency of this moment
            tx_screen_open(satellite_name(sat), text(TEXT_SATELLITE), &channel);
            return false;
        }
        if (direction != 0) {
            sql = (uint8_t)CLAMP(sql + direction, SQL_MIN, SQL_MAX);
            sql_shown_until = systime_get_ms() + SQL_SHOWN_MS;
            tune(true);
            ui_timer_start(SQL_SHOWN_MS); // drawn again without it after
            return true;
        }
        return false;
    }
    if (ev->type == UI_EVENT_ROTARY) {
        move_pass(ev->steps);
        return true;
    }
    if (step && ((ev->key == UI_KEY_UP) || (ev->key == UI_KEY_LEFT))) {
        move_pass(-1);
        return true;
    }
    if (step && ((ev->key == UI_KEY_DOWN) || (ev->key == UI_KEY_RIGHT))) {
        move_pass(1);
        return true;
    }
    return false;
}

static void draw_status(const char *item1, const char *item2, bool in_pass)
{
    bars_status_t bar = {0};

    bar.state = (in_pass ? BARS_RECEIVING : BARS_IDLE);
    bar.item1 = item1;
    bar.item1_bold = true;
    bar.item2 = item2;
    bars_draw_status(&bar);
}

// What is missing (the clock, the location, the keps) as the other results: under a title
static void draw_message(const char *line1, const char *line2)
{
    bars_draw_title(text(TEXT_SATELLITE), NULL);
    list_view_draw_text(line1, line2, THEME_COLOUR_TEXT);
    bars_draw_keys(NULL, text(TEXT_UI_BACK));
}

// Predicting: the satellites done so far as a bar under the text
static void draw_predicting(void)
{
    bars_draw_title(text(TEXT_SATELLITE), NULL);
    list_view_draw_text(text(TEXT_PREDICTING), NULL, THEME_COLOUR_TEXT);
    level_bar_draw(PROGRESS_X, PROGRESS_Y, FB_WIDTH - (2 * PROGRESS_X), PROGRESS_H,
                   (100 * predicted_shown) / MAX(satellite_count(), 1), THEME_COLOUR_ACCENT);
    bars_draw_keys(NULL, text(TEXT_UI_BACK));
}

static void draw_list(void)
{
    uint32_t now = datetime_now();
    char position[16];
    int top = (selected / LIST_VIEW_ROWS2) * LIST_VIEW_ROWS2;

    build_entries();
    snprintf(position, sizeof(position), "%d/%d", (entry_count > 0) ? (selected + 1) : 0, entry_count);
    bars_draw_title(text(TEXT_SATELLITE), position);

    if (entry_count == 0) {
        list_view_draw_text(text(TEXT_LIST_EMPTY), NULL, THEME_COLOUR_TEXT_LABEL);
    }
    for (int row = 0; (row < LIST_VIEW_ROWS2) && ((top + row) < entry_count); row++) {
        const entry_t *e = &entries[top + row];
        const satellite_pass_t *pass = satellite_pass(e->sat, e->pass);
        bool in_pass = (now >= pass->aos) && (now <= pass->los);
        char value[16];
        char sub[40];
        char d[16];
        list_view_row_t data = {.icon = ICONS_COUNT, .selected = ((top + row) == selected)};

        if (in_pass) {
            snprintf(value, sizeof(value), "%s", text(TEXT_UI_IN_PASS));
            format_duration(d, sizeof(d), (int32_t)(pass->los - now));
            snprintf(sub, sizeof(sub), "%s %d°   %s %s", text(TEXT_MAXIMUM), satellite_max_elevation(e->sat, e->pass),
                     text(TEXT_UI_TIME_LEFT), d);
        } else {
            format_hhmm(value, sizeof(value), pass->aos);
            snprintf(sub, sizeof(sub), "%s %d°   %d %s", text(TEXT_MAXIMUM), satellite_max_elevation(e->sat, e->pass),
                     (int)((pass->los - pass->aos + 30) / 60), text(TEXT_UI_MINUTES_SHORT));
        }
        data.name = satellite_name(e->sat);
        data.value = value;
        data.sub = sub;
        list_view_draw_row2(LIST_VIEW_TOP + (row * LIST_VIEW_ROW2_HEIGHT), &data);
    }
    bars_draw_keys((entry_count > 0) ? text(TEXT_UI_SELECT) : NULL, text(TEXT_UI_BACK));
}

// The track's points on the polar plot, worked out once for a pass: each draw (every second, and at each signal
// change with the squelch open) worked out all of them again, ~30 SGP4 steps, 60 ms of the UI task: the keys and
// their beeps late, the countdown and the Doppler jumping (#104)
#define TRACK_POINTS_MAX 128 // 42 minutes at TRACK_STEP_S; a longer pass: its points further apart

static struct {
    int sat;
    uint32_t aos;
    uint32_t los;
    uint32_t step; // seconds between the points
    int count;
    int16_t x[TRACK_POINTS_MAX];
    int16_t y[TRACK_POINTS_MAX];
} track = {.sat = -1};

static void track_work_out(const satellite_pass_t *pass)
{
    uint32_t span = pass->los - pass->aos;
    satellite_look_t look;

    track.sat = sat;
    track.aos = pass->aos;
    track.los = pass->los;
    track.step = TRACK_STEP_S;
    if ((span / track.step) >= TRACK_POINTS_MAX) {
        track.step = (span / (TRACK_POINTS_MAX - 1)) + 1;
    }
    track.count = 0;
    for (uint32_t t = pass->aos; (t <= pass->los) && (track.count < TRACK_POINTS_MAX); t += track.step) {
        int32_t x;
        int32_t y;

        satellite_look(sat, t, &look);
        gps_screen_sky_point(POLAR_CX, POLAR_CY, POLAR_R, look.azimuth, look.elevation, &x, &y);
        track.x[track.count] = (int16_t)x;
        track.y[track.count] = (int16_t)y;
        track.count++;
    }
}

static void draw_track(const satellite_pass_t *pass, uint32_t now)
{
    if ((track.sat != sat) || (track.aos != pass->aos) || (track.los != pass->los)) {
        track_work_out(pass);
    }
    for (int i = 1; i < track.count; i++) {
        bool done = ((track.aos + (uint32_t)i * track.step) <= now);

        if (done || (i & 1)) {
            draw_line(track.x[i - 1], track.y[i - 1], track.x[i], track.y[i], THEME_COLOUR_RX, done);
        }
    }
}

static void draw_look_value(int32_t y, text_id_t label, const char *value)
{
    draw_text(LOOK_X, y + 4, text(label), &font_roboto17, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT_LABEL);
    draw_text(LOOK_X + 40, y, value, &font_roboto22, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT);
}

// The time and the satellite's look of the frame: worked out once a frame (SGP4, a few ms), not for each strip of it
// (ui.c), so the strips also agree
static uint32_t pass_frame_look(satellite_look_t *out)
{
    static uint32_t frame = 0;
    static bool done = false;
    static uint32_t now;
    static satellite_look_t look;

    if (!done || (frame != ui_frame())) {
        now = datetime_now();
        satellite_look(sat, now, &look);
        frame = ui_frame();
        done = true;
    }
    *out = look;
    return now;
}

// A slim card as the channel screen's: its colour edge (green RX, red TX), the label, the frequency corrected for the
// Doppler shift (to 100 Hz), the shift on the right; "--": none of this kind
static void draw_freq_card(int32_t y, bool tx, uint32_t hz, uint32_t base)
{
    const freq_style_t *style = &FREQ_STYLE_DUAL_WATCH;
    theme_colour_t colour = (tx ? THEME_COLOUR_TX : THEME_COLOUR_RX);
    // the digits' ink centred (Saira's digits: 0.6 of its ascent high): the baseline under the middle by half of it
    int32_t baseline = y + (FREQ_CARD_H / 2) + ((style->large->ascent * 3) / 10);
    char buffer[16];

    card_draw(y, y + FREQ_CARD_H, CARD_RADIUS_SLIM, true, theme_colour(colour));
    draw_text(FREQ_IN_X, baseline - font_roboto12_bold.ascent, text(tx ? TEXT_UI_TX : TEXT_UI_RX), &font_roboto12_bold,
              FONT_ALIGN_LEFT, colour);
    if (hz == 0) {
        draw_text(FREQ_IN_X + FREQ_LABEL_W, baseline - font_roboto17.ascent, "--", &font_roboto17, FONT_ALIGN_LEFT,
                  THEME_COLOUR_TEXT_LABEL);
        return;
    }
    int32_t shift = (int32_t)hz - (int32_t)base;
    int32_t magnitude = (shift < 0) ? -shift : shift;

    snprintf(buffer, sizeof(buffer), "%lu.%04lu", (unsigned long)(hz / 1000000), (unsigned long)((hz % 1000000) / 100));
    (void)freq_text_draw(FREQ_IN_X + FREQ_LABEL_W, baseline - style->large->ascent, buffer, style,
                         (tx ? THEME_COLOUR_TEXT_LABEL : THEME_COLOUR_TEXT));
    snprintf(buffer, sizeof(buffer), "%c%d.%dk", ((shift < 0) ? '-' : '+'), (int)(magnitude / 1000),
             (int)((magnitude % 1000) / 100));
    draw_text(FB_WIDTH - WIDGET_SAFE - 8, baseline - font_roboto17.ascent, buffer, &font_roboto17, FONT_ALIGN_RIGHT,
              THEME_COLOUR_TEXT_DIM);
}

static void draw_pass(void)
{
    // As the main firmware: "Voice", "APRS", "CW Rx"
    const char *kind_name = (freq_kind == SATELLITE_FREQ_VOICE)  ? text(TEXT_VOICE_PROMPT_LEVEL_1)
                            : (freq_kind == SATELLITE_FREQ_APRS) ? text(TEXT_APRS)
                                                                 : text(TEXT_CW_RX);
    satellite_look_t look;
    uint32_t now = pass_frame_look(&look);
    int p = shown_pass();
    const satellite_pass_t *pass = (p >= 0) ? satellite_pass(sat, p) : NULL;
    bool in_pass = pass && (now >= pass->aos) && (now <= pass->los);
    char buffer[40];
    char d[16];
    int32_t cx = WIDGET_SAFE;

    draw_status("SAT", kind_name, in_pass);

    // The header line: the name, the time left in the pass or the time to it (in the pass no tag of its own: the time
    // left says it, #348)
    if (pass) {
        if (in_pass) {
            format_duration(d, sizeof(d), (int32_t)(pass->los - now));
            snprintf(buffer, sizeof(buffer), "%s %s", text(TEXT_UI_TIME_LEFT), d);
        } else {
            format_duration(d, sizeof(d), (int32_t)(pass->aos - now));
            snprintf(buffer, sizeof(buffer), "%s %s", text(TEXT_UI_TIME_TO), d);
        }
    } else {
        snprintf(buffer, sizeof(buffer), "%s: %s", text(TEXT_PASS), text(TEXT_NONE));
    }
    header_line_draw(HEADER_LINE_Y, satellite_name(sat), buffer);

    // Polar plot: the track, the satellite now
    gps_screen_draw_sky(POLAR_CX, POLAR_CY, POLAR_R, false);
    if (pass) {
        draw_track(pass, now);
        if (in_pass) {
            int32_t px;
            int32_t py;

            gps_screen_sky_point(POLAR_CX, POLAR_CY, POLAR_R, look.azimuth, look.elevation, &px, &py);
            draw_fill_circle(px, py, 5 * 4, THEME_COLOUR_RX);
        }
    }

    // Azimuth, elevation now, maximum of the pass
    snprintf(buffer, sizeof(buffer), "%d°", look.azimuth);
    draw_look_value(92, TEXT_AZIMUTH, in_pass ? buffer : "--");
    snprintf(buffer, sizeof(buffer), "%d°", look.elevation);
    draw_look_value(120, TEXT_ELEVATION, in_pass ? buffer : "--");
    if (pass) {
        snprintf(buffer, sizeof(buffer), "%d°", satellite_max_elevation(sat, p));
        draw_look_value(148, TEXT_MAXIMUM, buffer);
    }

    // The downlink's signal beside them, the S meter's scale upright: the antenna turned to its best
    s_meter_data_t meter = {0};

    s_meter_set_signal(&meter, frame_signal_dbm());
    s_meter_draw_column(SIGNAL_X, SIGNAL_Y, SIGNAL_W, SIGNAL_H, &meter);

    // The frequencies corrected for the Doppler shift on their cards
    const satellite_freq_t *nominal = satellite_freq(sat, freq_kind);

    draw_freq_card(FREQ_CARD_Y, false, look.rx_hz[freq_kind], nominal->rx_hz);
    draw_freq_card(FREQ_CARD_Y + FREQ_CARD_H + FREQ_CARD_GAP, true, look.tx_hz[freq_kind], nominal->tx_hz);

    // The chips: the satellite's tone, the squelch a moment after a change (the knob, LEFT / RIGHT)
    if ((nominal->tx_ctcss != 0) && (nominal->tx_ctcss != 0xFFFF) && ((nominal->tx_ctcss & 0x8000) == 0)) {
        snprintf(buffer, sizeof(buffer), "%d.%d Hz", nominal->tx_ctcss / 10, nominal->tx_ctcss % 10);
        cx = chip_draw_icon(cx, CHIPS_Y, ICONS_TONE, buffer, &font_roboto17, THEME_COLOUR_ACCENT, true);
    }
    if ((int32_t)(sql_shown_until - ui_frame_ms()) > 0) {
        snprintf(buffer, sizeof(buffer), "%d%%", (sql - SQL_MIN) * 5);
        (void)chip_draw_icon(cx, CHIPS_Y, ICONS_SQUELCH, buffer, &font_roboto17, THEME_COLOUR_ACCENT, true);
    }
    bars_draw_keys(kind_name, text(TEXT_UI_BACK));
}

// The passes of the satellite, one at a time: its name as the title, the pass's start, maximum and duration as rows
static void draw_passes(void)
{
    int p = shown_pass();
    char buffer[40];
    char position[16];

    snprintf(position, sizeof(position), "%d/%d", p + 1, satellite_pass_count(sat));
    bars_draw_title(satellite_name(sat), position);

    if (p >= 0) {
        const satellite_pass_t *pass = satellite_pass(sat, p);
        datetime_fields_t t;
        list_view_row_t row = {.icon = ICONS_COUNT, .value = buffer};

        datetime_to_fields(pass->aos + local_offset(), &t);
        snprintf(buffer, sizeof(buffer), "%02u-%02u  %02u:%02u", t.month, t.day, t.hour, t.minute);
        row.name = text(TEXT_UI_START);
        list_view_draw_row(0, &row);

        snprintf(buffer, sizeof(buffer), "%d°", satellite_max_elevation(sat, p));
        row.name = text(TEXT_MAXIMUM);
        list_view_draw_row(1, &row);

        snprintf(buffer, sizeof(buffer), "%d %s", (int)((pass->los - pass->aos + 30) / 60), text(TEXT_MINUTES));
        row.name = text(TEXT_UI_DURATION);
        list_view_draw_row(2, &row);
    } else {
        list_view_draw_text(text(TEXT_LIST_EMPTY), NULL, THEME_COLOUR_TEXT_LABEL);
    }
    bars_draw_keys(NULL, text(TEXT_UI_BACK));
}

static void draw(void)
{
    if (!has_clock) {
        draw_message(text(TEXT_TIME), text(TEXT_NOT_SET));
    } else if (!has_location) {
        draw_message(text(TEXT_LOCATION), text(TEXT_NOT_SET));
    } else if (satellite_count() == 0) {
        draw_message(text(TEXT_LIST_EMPTY), text(TEXT_UI_NO_KEPS));
    } else if (!predicted) {
        draw_predicting();
    } else if (view == VIEW_LIST) {
        draw_list();
    } else if (view == VIEW_PASS) {
        draw_pass();
    } else {
        draw_passes();
    }
}

const ui_screen_t satellite_screen = {
    .enter = enter,
    .leave = leave,
    .handle = handle,
    .draw = draw,
    .channel = radio_channel,
};
