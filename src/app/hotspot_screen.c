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
 * OpenDMR, screen: the DMR hotspot (uiHotspot.c), over every other screen while the hotspot runs
 * (services/hotspot.c). Shown when a host talks MMDVM on the cable (hotspot_screen_hook()), it starts the hotspot;
 * the hotspot ending (MMDVMHost silent for 20 s) takes it away, the home screen's channel goes back to the radio.
 * While it is shown the hotspot tunes the radio (hotspot.c), the UI leaves it alone (UI_CHANNEL_KEPT). Keys do
 * nothing, but the right key with BlueDV, which ends it (MMDVMHost would not recover from a hotspot that went away).
 *
 *   status bar: DMR, the colour code, receiving / transmitting
 *   "Hotspot" and the power, then the call (the caller's ID and the TG / PC) received or transmitted, else the host's
 *   IP address
 *   the frequency (RX when receiving, TX when transmitting)
 */

#include <stdio.h>
#include <string.h>
#include "widgets.h"
#include "draw.h"
#include "fonts.h"
#include "text.h"
#include "hotspot.h"
#include "hotspot_screen.h"

// The card style (widgets.h): "Hotspot" and the power on the header line; the call plain (an RX / TX tag, the caller's
// ID large under it, the TG / PC on a chip under that); the frequency on a card of its own (cards are for frequencies)
#define CALL_Y       60 // the call's room: the tag, the ID; what isn't a call centred in it
#define CALL_H       72
#define TAG_H        20
#define ID_Y         (CALL_Y + TAG_H + 2)
#define ID_H         (CALL_Y + CALL_H - ID_Y)
#define CHIPS_GAP    4 // under the call's room
#define FREQ_CARD_Y  168
#define FREQ_CARD_H  56
#define FREQ_LABEL_W 26                            // the frequency after "RX" / "TX" (channel_panel.c)
#define EDGE_IN_X    (WIDGET_SAFE + CARD_EDGE + 8) // text on a card after its colour edge
#define IN_RIGHT     (FB_WIDTH - WIDGET_SAFE - 8)
#define CALL_RIGHT   (FB_WIDTH - WIDGET_SAFE)

static bool shown = false;

bool hotspot_screen_hook(const ui_event_t *ev)
{
    if ((ev->type == UI_EVENT_DATA) && (ev->what & UI_DATA_HOTSPOT) && hotspot_wanted() && !shown) {
        ui_push(&hotspot_screen, (void *)1);
    }
    return false;
}

static void enter(void *arg)
{
    if (arg) {
        shown = true;
        hotspot_start();
    }
}

static void leave(void)
{
    shown = false;
}

static bool handle(const ui_event_t *ev)
{
    hotspot_status_t s;

    if (ev->type == UI_EVENT_DATA) {
        if ((ev->what & UI_DATA_HOTSPOT) && !hotspot_active()) {
            ui_pop(); // ended
            return false;
        }
        return true;
    }
    hotspot_get_status(&s);
    if ((ev->type == UI_EVENT_KEY_RELEASE) && (ev->key == UI_KEY_RED) && s.bluedv) {
        hotspot_stop();
    }
    return false;
}

// The channel of the screen (ui_screen_t.channel): the hotspot's, set by the hotspot task at its moments
static const codeplug_channel_t *radio_channel(void)
{
    return UI_CHANNEL_KEPT;
}

// A call (received or transmitted): a tag "RX" / "TX" in its colour, the text large under it in the text colour
static void draw_call(const char *call, bool tx)
{
    static const font_t *const fonts[] = {&font_roboto44_bold, &font_roboto32_bold};

    (void)tag_draw(WIDGET_SAFE, CALL_Y, TAG_H, ICONS_COUNT, text(tx ? TEXT_UI_TX : TEXT_UI_RX), &font_roboto12_bold,
                   (tx ? THEME_COLOUR_TX : THEME_COLOUR_RX));
    layout_text(call, fonts, 2, WIDGET_SAFE, ID_Y, CALL_RIGHT - WIDGET_SAFE, ID_H, THEME_COLOUR_TEXT);
}

// What isn't a call (waiting, POCSAG, the host's address): 20 px in the second text colour, centred in the call's room
static void draw_idle(const char *what)
{
    draw_text_fitted(WIDGET_SAFE, CALL_Y + ((CALL_H - font_roboto20.line_height) / 2), what, &font_roboto20,
                     CALL_RIGHT - WIDGET_SAFE, THEME_COLOUR_TEXT_SECOND);
}

// The frequency's card: "RX" / "TX" (receiving or transmitting) and the frequency in the channel screen's style, "MHz"
// on its baseline at the right
static void draw_frequency(bool tx, uint32_t frequency)
{
    const freq_style_t *style = &FREQ_STYLE_CHANNEL;
    theme_colour_t colour = tx ? THEME_COLOUR_TX : THEME_COLOUR_RX;
    int32_t baseline = FREQ_CARD_Y + (FREQ_CARD_H / 2) + ((style->large->ascent * 3) / 10); // the digits centred
    char buffer[16];

    card_draw(FREQ_CARD_Y, FREQ_CARD_Y + FREQ_CARD_H, CARD_RADIUS, true, theme_colour(colour));
    draw_text(EDGE_IN_X, baseline - font_roboto12_bold.ascent, text(tx ? TEXT_UI_TX : TEXT_UI_RX), &font_roboto12_bold,
              FONT_ALIGN_LEFT, colour);
    digit_entry_format_frequency(frequency, buffer, sizeof(buffer));
    (void)freq_text_draw(EDGE_IN_X + FREQ_LABEL_W, baseline - style->large->ascent, buffer, style, THEME_COLOUR_TEXT);
    draw_text(IN_RIGHT, baseline - FREQ_UNIT_FONT->ascent, "MHz", FREQ_UNIT_FONT, FONT_ALIGN_RIGHT,
              THEME_COLOUR_TEXT_DIM);
}

static void draw(void)
{
    char buffer[40];
    char cc[8];
    hotspot_status_t s;
    bars_status_t bar = {0};
    bool tx;

    hotspot_get_status(&s);
    tx = (s.show == HOTSPOT_SHOW_TX) || (s.show == HOTSPOT_SHOW_CW);
    snprintf(cc, sizeof(cc), "CC%u", s.colour_code);
    bar.state = tx ? BARS_TRANSMITTING : ((s.show == HOTSPOT_SHOW_RX) ? BARS_RECEIVING : BARS_IDLE);
    bar.item1 = "DMR";
    bar.item1_bold = true;
    bar.item2 = cc;
    bars_draw_status(&bar);

    // "Hotspot", the power on the right (none while waiting)
    header_line_draw(HEADER_LINE_Y, text(TEXT_HOTSPOT_MODE),
                     ((s.show != HOTSPOT_SHOW_WAITING) && (s.power_level >= 0)) ? bars_power_label(s.power_level)
                                                                                : NULL);

    switch (s.show) {
        case HOTSPOT_SHOW_WAITING:
            draw_idle(text(TEXT_UI_HOTSPOT_WAITING));
            break;
        case HOTSPOT_SHOW_CW:
            draw_call("<CW ID>", true);
            break;
        case HOTSPOT_SHOW_RX:
        case HOTSPOT_SHOW_TX:
            snprintf(buffer, sizeof(buffer), "ID %lu", (unsigned long)s.source);
            draw_call(buffer, tx);
            if (s.destination != 0) { // the TG or PC on a chip under it
                snprintf(buffer, sizeof(buffer), "%s %lu", text(s.private_call ? TEXT_PC : TEXT_TG),
                         (unsigned long)s.destination);
                (void)chip_draw_icon(WIDGET_SAFE, CALL_Y + CALL_H + CHIPS_GAP,
                                     (s.private_call ? ICONS_CONTACT : ICONS_TALKGROUP), buffer, &font_roboto17,
                                     (tx ? THEME_COLOUR_TX : THEME_COLOUR_RX), true);
            }
            break;
        default:
            if (s.pocsag) {
                draw_idle("<POCSAG>");
            } else if (s.ip[0]) {
                draw_idle(s.ip);
            }
            break;
    }

    if (s.show != HOTSPOT_SHOW_WAITING) {
        draw_frequency(tx, tx ? s.tx_freq : s.rx_freq);
    }
}

const ui_screen_t hotspot_screen = {
    .enter = enter,
    .leave = leave,
    .handle = handle,
    .draw = draw,
    .channel = radio_channel,
};
