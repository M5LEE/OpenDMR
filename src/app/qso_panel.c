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
 * OpenDMR, the DMR caller panel (uiUtilities.c renderQSODataDM32(), DM-32 drawing; docs/manual dmr-rx): receiving and
 * the ID, the callsign; the name, the city and state (an option), the country (the database of tools/ids/id_db.py;
 * the country from the ID's first digits when it is not in it), the position when the call carries an ETSI GPS Info LC
 * (the distance and direction from ours, or its coordinates when ours is not known: position.c), as many as are known,
 * as large as they fit; the talk group over the S meter.
 */

#include <stdio.h>
#include <string.h>
#include "widgets.h"
#include "draw.h"
#include "fonts.h"
#include "icons.h"
#include "text.h"
#include "radio.h"
#include "frame_values.h"
#include "codeplug.h"
#include "codeplug_text.h"
#include "last_heard.h"
#include "dmr_ids.h"
#include "position.h"
#include "extra_options.h"
#include "systime.h"
#include "vfo_screen.h"
#include "qso_panel.h"

// Fixed lines, whatever is known (the position comes a second or two into a call: nothing moves when it does). The
// card style (widgets.h): the caller on a plain card (no colour edge), the chips under it (the talk group, the
// call's time, the NAC or RAN); the frequencies at the card's foot; the caller's position beside the country
#define CARD_Y       60
#define CARD_H       154 // the callsign, the three lines (name, place, country), the frequencies at its foot
#define CARD_H_SHORT 96  // a mode with callsigns only (M17, YSF, D-STAR): the callsign, the frequencies
#define IN_X         (WIDGET_SAFE + 10) // as the channel screen's name card
#define CALLSIGN_Y   (CARD_Y - 2) // roboto44_bold's line top: its capitals' ink from row 8 of the card
#define CHIPS_GAP    8            // under the card
#define FOOT_LINE    32  // the frequencies' hairline from the card's bottom
#define FOOT_TEXT    26  // their text line's top from the card's bottom
#define S_METER_Y    250 // the compact one, as on the channel and VFO screens
#define ALL_CALL     0xFFFFFF

enum {
    DETAIL_NAME = 0,
    DETAIL_PLACE,
    DETAIL_COUNTRY,
    DETAILS
};

static const int32_t DETAIL_Y[DETAILS] = {CARD_Y + 46, CARD_Y + 73, CARD_Y + 95};

static const font_t *const DETAIL_FONTS[DETAILS] = {&font_roboto24_bold, &font_roboto20, &font_roboto20};

// The channel's frequencies at the foot of the caller's card, under a hairline: the receive one in the text colour,
// the transmit one in its colour, as the dual watch shows them (Saira 17; "--": receive only; "RX" / "TX" labels: no
// room for both); none on a channel with the frequencies hidden
static void draw_frequencies(int32_t card_bottom)
{
    static codeplug_channel_t channel; // not on the UI task's stack
    const freq_style_t *style = &FREQ_STYLE_DUAL_WATCH;
    const int32_t top = card_bottom - FOOT_TEXT;
    const int32_t baseline = top + font_roboto17.ascent;
    char shown[16];

    if (!fb_window_rows(card_bottom - FOOT_LINE - 2, card_bottom) || !radio_get_channel(&channel) ||
        (!vfo_screen_is_home() && extra_option(EXTRA_OPTION_HIDE_FREQUENCY))) {
        return;
    }
    separator_draw(IN_X, card_bottom - FOOT_LINE, FB_WIDTH - WIDGET_SAFE - 10 - IN_X);
    for (int tx = 0; tx < 2; tx++) {
        uint32_t frequency = tx ? channel.tx_freq : channel.rx_freq;

        if (tx && codeplug_channel_rx_only(&channel)) {
            snprintf(shown, sizeof(shown), "--");
        } else {
            snprintf(shown, sizeof(shown), "%lu.%05lu", (unsigned long)(frequency / 100000),
                     (unsigned long)(frequency % 100000));
        }
        (void)freq_text_draw(tx ? (FB_WIDTH / 2) + 6 : IN_X, baseline - style->large->ascent, shown, style,
                             tx ? THEME_COLOUR_TX : THEME_COLOUR_TEXT);
    }
}

static const theme_colour_t DETAIL_COLOURS[DETAILS] = {THEME_COLOUR_TEXT, THEME_COLOUR_TEXT_LABEL,
                                                       THEME_COLOUR_TEXT_LABEL};

// The chips under the caller's card, left to right while they fit (a long talk group name first)
typedef struct {
    int32_t x;
    int32_t y;
} chips_t;

static void chip_add(chips_t *chips, icons_id_t icon, const char *chip_text, theme_colour_t colour, bool strong)
{
    const font_t *font = &font_roboto17;

    if (chip_text && chip_text[0] && ((chips->x + chip_width(icon, chip_text, font)) <= (FB_WIDTH - WIDGET_SAFE))) {
        chips->x = chip_draw_icon(chips->x, chips->y, icon, chip_text, font, colour, strong);
    }
}

static void chip_add_time(chips_t *chips)
{
    uint32_t s = frame_call_seconds();
    char buffer[12];

    snprintf(buffer, sizeof(buffer), "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
    chip_add(chips, ICONS_COUNT, buffer, THEME_COLOUR_TEXT_DIM, false);
}

static uint32_t info_id = 0; // the caller of info (the database is read once a caller)
static bool info_found = false;
static dmr_ids_info_t info;
static char country[64];

// The caller's text of the last heard list ("callsign name ..." of the contacts or the DMR IDs, else the talker
// alias; the alias first with the TA priorities of the settings), "" when not known
static void caller_text(uint32_t id, char *out, size_t size)
{
    last_heard_entry_t entry;

    out[0] = '\0';
    // Search all last heard entries for this ID (not just position 0) because the
    // talker alias arrives in a separate LC block and may not be at position 0 yet
    for (int i = 0; i < last_heard_count(); i++) {
        if (last_heard_get(i, &entry) && !last_heard_is_callsign(&entry) && (entry.id == id)) {
            bool alias = (entry.talker_alias[0] != 0) && (dmr_ids_talker_alias_first() || (entry.text[0] == 0));

            snprintf(out, size, "%s", alias ? entry.talker_alias : entry.text);
            return;
        }
    }
}

// "callsign rest": the callsign alone, then the rest (uiUtilitySplitCallsign())
// The large line: 44 px bold (ASCII only, tools/fonts/regen_fonts.py), 32 px bold when the callsign doesn't fit or has
// a letter beyond ASCII (a talker alias with a name: 32 px has Latin-1 and Latin Extended-A, and a font file's glyphs)
static const font_t *callsign_font(const char *callsign, int32_t width)
{
    if (!font_has_text(&font_roboto44_bold, callsign) || (font_text_width(&font_roboto44_bold, callsign) > width)) {
        return &font_roboto32_bold;
    }
    return &font_roboto44_bold;
}

static void split_callsign(const char *text, char *callsign, size_t callsign_size, char *rest, size_t rest_size)
{
    const char *space = strchr(text, ' ');
    int length = (int)(space ? (size_t)(space - text) : strlen(text));

    snprintf(callsign, callsign_size, "%.*s", length, text);
    rest[0] = '\0';
    if (space) {
        while (*space == ' ') {
            space++;
        }
        snprintf(rest, rest_size, "%s", space);
    }
}

// The caller's place from the database (ours: tools/ids/id_db.py), the country from the ID when it is not in it
static void look_up(uint32_t id)
{
    if (id != info_id) {
        info_id = id;
        info_found = dmr_ids_info(id, &info);
        if (info_found && info.country[0]) {
            snprintf(country, sizeof(country), "%s", info.country);
        } else {
            (void)dmr_ids_country(id, country, sizeof(country));
        }
    }
}

// A talk group's name: its group call contact's, else ""
static void group_name(uint32_t tg, char *out, size_t size)
{
    codeplug_contact_t contact;
    int index = codeplug_contact_find(tg, CODEPLUG_CALL_GROUP, 0);

    out[0] = '\0';
    if ((index > 0) && codeplug_get_contact(index, &contact)) {
        codeplug_text_name(contact.name, CODEPLUG_NAME_LENGTH, out, size);
    }
}

// lookup: the caller looked up in the DMR IDs (its name, place, country: dmr_ids_lookup_for()), else its ID alone
static void draw(const dmr_call_t *call, const char *mode, const char *status_item, const char *bottom_right,
                 const char *channel_name, const char *power, const char *tg_right, bool lookup)
{
    bool private_call = ((call->tg_or_pc >> 24) == LAST_HEARD_PC_FLAG);
    uint32_t called = call->tg_or_pc & 0xFFFFFF;
    const font_t *call_font; // callsign_font()
    bars_status_t status = {.state = BARS_RECEIVING};
    s_meter_data_t meter = {.active = true, .open = true, .compact = true};
    bars_mode_t bottom = {.mode = mode, .item1 = power, // as the screen's (NXDN48: 6.25 kHz)
                                .item2 = (mode && (strcmp(mode, "NXDN") == 0)) ? "6.25K" : "12.5K"};
    char caller[LAST_HEARD_TEXT_SIZE];
    char callsign[LAST_HEARD_TEXT_SIZE];
    char rest[LAST_HEARD_TEXT_SIZE];
    char id[20];
    char location[32];
    char place[96];
    char line[40];
    char tg_name[LAST_HEARD_TEXT_SIZE] = "";
    const char *details[DETAILS];

    s_meter_set_signal(&meter, frame_signal_dbm());
    status.item1 = status_item;
    status.item1_bold = true;
    if (bottom_right) { // DMR: the timeslot and colour code where the channel and VFO screens have them
        bottom.item2 = NULL;
        bottom.right = bottom_right;
    }
    bars_draw_status(&status);

    caller[0] = '\0';
    if (lookup) {
        caller_text(call->source, caller, sizeof(caller));
    }
    // no identity: source 0 or the all-call address (only P25 draws such a call: an LDU1 without a source, #324;
    // the DMR and NXDN screens draw none with source 0)
    if ((call->source == 0) || (call->source == ALL_CALL)) {
        snprintf(callsign, sizeof(callsign), "%s", text(TEXT_UNKNOWN));
        rest[0] = '\0';
        id[0] = '\0';
    } else if (caller[0] == '\0') {
        snprintf(callsign, sizeof(callsign), "%lu", (unsigned long)call->source);
        rest[0] = '\0';
        id[0] = '\0'; // the number is already the large line
    } else {
        split_callsign(caller, callsign, sizeof(callsign), rest, sizeof(rest));
        snprintf(id, sizeof(id), "%lu", (unsigned long)call->source);
    }

    if (private_call) {
        if (called == codeplug_get_dmr_id()) {
            snprintf(line, sizeof(line), "%s %lu", text(TEXT_UI_ME), (unsigned long)called);
        } else {
            snprintf(line, sizeof(line), "%s %lu", text(TEXT_UI_PC_TO), (unsigned long)called);
        }
    } else {
        if (called == ALL_CALL) {
            snprintf(line, sizeof(line), "%s", text(TEXT_ALL_CALL));
        } else {
            snprintf(line, sizeof(line), "%s %lu", text(TEXT_TG), (unsigned long)called);
            group_name(called, tg_name, sizeof(tg_name));
            if (strcmp(tg_name, line) == 0) {
                tg_name[0] = '\0'; // named as its number: once (as the channel screen)
            }
        }
    }

    // The channel (or VFO) on the left, the caller's ID on the right: the page's header line (card.c)
    header_line_draw(HEADER_LINE_Y, channel_name, id);

    // The caller's card: the callsign large, the lines known under it
    const int32_t in_width = FB_WIDTH - WIDGET_SAFE - 8 - IN_X;

    card_draw(CARD_Y, CARD_Y + CARD_H, CARD_RADIUS, false, 0);
    draw_frequencies(CARD_Y + CARD_H);
    call_font = callsign_font(callsign, in_width);
    draw_text(IN_X, CALLSIGN_Y + (font_roboto44_bold.ascent - call_font->ascent), callsign, call_font, FONT_ALIGN_LEFT,
              THEME_COLOUR_TEXT);

    if (lookup) {
        look_up(call->source);
    }
    details[DETAIL_NAME] = rest;
    place[0] = '\0';
    if (lookup && info_found && !extra_option(EXTRA_OPTION_HIDE_CALLER_PLACE) && (info.city[0] || info.state[0])) {
        snprintf(place, sizeof(place), "%.47s%s%.45s", info.city, ((info.city[0] && info.state[0]) ? ", " : ""),
                 info.state);
    }
    details[DETAIL_PLACE] = place;
    details[DETAIL_COUNTRY] = lookup ? country : ""; // the country from a DMR ID's digits

    // The caller's position (ETSI GPS Info LC), when the call carries it: on the country's line, on the right (its
    // icon, the distance and direction, or the coordinates), the country before it
    int32_t country_width = in_width;

    if (call->has_location && fb_window_rows(DETAIL_Y[DETAIL_COUNTRY] - 4, DETAIL_Y[DETAIL_COUNTRY] + 28)) {
        const font_t *font = DETAIL_FONTS[DETAIL_COUNTRY];
        int32_t right = IN_X + in_width;

        position_format(location, sizeof(location), call->latitude_e5, call->longitude_e5);
        if (font_text_width(font, location) > ((in_width * 2) / 3)) {
            position_format_short(location, sizeof(location), call->latitude_e5, call->longitude_e5);
        }
        right -= font_text_width(font, location);
        draw_text(right, DETAIL_Y[DETAIL_COUNTRY], location, font, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT_SECOND);
        right -= ICONS_WIDTH + 4;
        icons_draw(right, DETAIL_Y[DETAIL_COUNTRY] + ((font->line_height - ICONS_SIZE) / 2), ICONS_LOCATION,
                   THEME_COLOUR_RX);
        country_width = right - 10 - IN_X;
    }
    for (int i = 0; i < DETAILS; i++) {
        if (details[i][0] && ((i != DETAIL_COUNTRY) || (country_width > 0))) {
            draw_text_fitted(IN_X, DETAIL_Y[i], details[i], DETAIL_FONTS[i],
                             (i == DETAIL_COUNTRY) ? country_width : in_width, DETAIL_COLOURS[i]);
        }
    }

    // The chips: the talk group (its name, the number after it), the call's time, the NAC / RAN (tg_right)
    chips_t chips = {.x = WIDGET_SAFE, .y = CARD_Y + CARD_H + CHIPS_GAP};

    chip_add(&chips, (private_call ? ICONS_CONTACT : ICONS_TALKGROUP), (tg_name[0] ? tg_name : line), THEME_COLOUR_RX,
             true);
    if (tg_name[0]) {
        chip_add(&chips, ICONS_COUNT, line, THEME_COLOUR_TEXT_DIM, false);
    }
    chip_add_time(&chips);
    chip_add(&chips, ICONS_COUNT, tg_right, THEME_COLOUR_TEXT_DIM, false);
    s_meter_draw(S_METER_Y, &meter);
    bars_draw_mode(&bottom);
}

void qso_panel_draw(const dmr_call_t *call, const char *channel_name, uint8_t colour_code, const char *power)
{
    char ts_cc[16];

    snprintf(ts_cc, sizeof(ts_cc), "TS%d  CC%u", call->timeslot + 1, (unsigned)colour_code);
    draw(call, "DMR", NULL, ts_cc, channel_name, power, NULL, true);
}

void qso_panel_draw_p25(const p25_call_t *call, const char *channel_name, const char *power)
{
    dmr_call_t shown = {.source = call->src, .tg_or_pc = p25_call_tg_or_pc(call)};
    char nac_text[12];
    char voice[12]; // trunk following: the voice channel's frequency, MHz (5 decimals only when needed)

    snprintf(nac_text, sizeof(nac_text), "NAC %03X", call->nac);
    if (call->voice_freq % 10) {
        snprintf(voice, sizeof(voice), "%lu.%05lu", (unsigned long)(call->voice_freq / 100000),
                 (unsigned long)(call->voice_freq % 100000));
    } else {
        snprintf(voice, sizeof(voice), "%lu.%04lu", (unsigned long)(call->voice_freq / 100000),
                 (unsigned long)((call->voice_freq % 100000) / 10));
    }
    draw(&shown, "P25", call->voice_freq ? voice : NULL, NULL, channel_name, power, nac_text,
         dmr_ids_lookup_for(CODEPLUG_MODE_P25));
}

// a call of a mode with callsigns (M17, YSF, D-STAR): src ("" not known yet: the mode's name shown dimmed), to,
// status_item on the status bar (or NULL), to_right right of the destination (or NULL)
static void draw_callsign_call(const char *mode, const char *src, const char *to, const char *status_item,
                               const char *to_right, const char *channel_name, const char *power)
{
    const font_t *call_font; // callsign_font()
    bars_status_t status = {.state = BARS_RECEIVING};
    s_meter_data_t meter = {.active = true, .open = true, .compact = true};
    bars_mode_t bottom = {.mode = mode, .item1 = power, .item2 = "12.5K"};
    const char *callsign = src[0] ? src : mode;

    s_meter_set_signal(&meter, frame_signal_dbm());
    status.item1 = status_item;
    status.item1_bold = true;
    bars_draw_status(&status);

    header_line_draw(HEADER_LINE_Y, channel_name, NULL);
    card_draw(CARD_Y, CARD_Y + CARD_H_SHORT, CARD_RADIUS, false, 0);
    draw_frequencies(CARD_Y + CARD_H_SHORT);
    call_font = callsign_font(callsign, FB_WIDTH - WIDGET_SAFE - 8 - IN_X);
    draw_text(IN_X, CALLSIGN_Y + (font_roboto44_bold.ascent - call_font->ascent), callsign, call_font, FONT_ALIGN_LEFT,
              src[0] ? THEME_COLOUR_TEXT : THEME_COLOUR_TEXT_LABEL);

    // The chips: to whom, the call's time, the DG-ID or the repeater (to_right)
    chips_t chips = {.x = WIDGET_SAFE, .y = CARD_Y + CARD_H_SHORT + CHIPS_GAP};
    chip_add(&chips, ICONS_TALKGROUP, to, THEME_COLOUR_RX, true);
    chip_add_time(&chips);
    chip_add(&chips, ICONS_COUNT, to_right, THEME_COLOUR_TEXT_DIM, false);
    s_meter_draw(S_METER_Y, &meter);
    bars_draw_mode(&bottom);
}

void qso_panel_draw_m17(const m17_call_t *call, const char *channel_name, const char *power)
{
    const char *to = (strcmp(call->dst, "ALL") == 0) ? text(TEXT_ALL_CALL) : call->dst;

    draw_callsign_call("M17", call->src, to, call->muted ? "DATA" : NULL, NULL, channel_name, power);
}

void qso_panel_draw_ysf(const ysf_call_t *call, const char *channel_name, const char *power)
{
    // ten '*' (or not known yet): a group / CQ call
    const char *to = (!call->dst[0] || (call->dst[0] == '*')) ? text(TEXT_ALL_CALL) : call->dst;
    char dgid[12];

    snprintf(dgid, sizeof(dgid), "DG-ID %u", (unsigned)call->dgid);
    draw_callsign_call("YSF", call->src, to, call->muted ? "VW" : NULL, dgid, channel_name, power);
}

void qso_panel_draw_dstar(const dstar_call_t *call, const char *channel_name, const char *power)
{
    char src[16];
    const char *to = (!call->ur[0] || !strcmp(call->ur, "CQCQCQ")) ? text(TEXT_ALL_CALL) : call->ur;
    const char *rpt = (call->rpt1[0] && strcmp(call->rpt1, "DIRECT")) ? call->rpt1 : NULL;

    if (call->my2[0]) {
        snprintf(src, sizeof(src), "%s/%s", call->my1, call->my2);
    } else {
        snprintf(src, sizeof(src), "%s", call->my1);
    }
    draw_callsign_call("D-STAR", src, to, NULL, rpt, call->msg[0] ? call->msg : channel_name, power);
}

void qso_panel_draw_nxdn(const nxdn_call_t *call, const char *channel_name, const char *power)
{
    dmr_call_t shown = {.source = call->src, .tg_or_pc = nxdn_call_tg_or_pc(call)};
    char ran_text[12];

    snprintf(ran_text, sizeof(ran_text), "RAN %u", (unsigned)call->ran);
    draw(&shown, call->rate9600 ? "NXDN96" : "NXDN", NULL, NULL, channel_name, power, ran_text,
         dmr_ids_lookup_for(CODEPLUG_MODE_NXDN));
}
