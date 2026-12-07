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

#include "widgets.h"
#include "draw.h"
#include "fonts.h"
#include "text.h"

// Layout of docs/ui-design.md 5.1 in the card style (card.c), in LCD pixels, between the safe margins (WIDGET_SAFE).
// The rows from ZONE_Y: zone, the name on a card, RX and TX on slim cards with their colour edges, the chips (the
// talk group or tone, the squelch), the last heard callers (two rows), to the S meter (250). The room in the middle
// goes to the last heard callers; without any, to the frequencies (RX and TX on taller cards alike); with the
// frequencies hidden, to the name. Rows left out give their room to the name (layout.c)
#define ZONE_Y 38
enum { ROW_ZONE, ROW_NAME, ROW_RX, ROW_TX, ROW_LINE, ROW_RECENT, ROWS };
static const int16_t row_heights[ROWS] = {24, 48, 30, 30, 32, 44};
#define CARD_GAP          4 // under each card
#define FREQ_CARD_H       26
#define IN_X              (WIDGET_SAFE + 10)            // text on a card without an edge
#define FREQ_IN_X         (WIDGET_SAFE + CARD_EDGE + 8) // text on a card after its colour edge
#define FREQ_TALL_EXTRA   22 // RX and TX taller by this each (no last heard callers): their rows 52, the cards 48
#define FREQ_TALL_LABEL_X 26 // the frequency after "RX" / "TX", as on a slim card
#define UNIT_RIGHT        (FB_WIDTH - WIDGET_SAFE - 8) // "MHz" ends here
#define RECENT_ROW_HEIGHT 22
#define RECENT_DOT_Q      12 // the dot before a caller: 3 px radius in quarter pixels

// The colour edge and the RX / TX label of a frequency card: green RX, red TX, dimmed (as the VFO card the keys don't
// change: a channel's frequencies are not changed here)
static uint16_t edge_colour(bool tx)
{
    return card_edge_dimmed(theme_colour(tx ? THEME_COLOUR_TX : THEME_COLOUR_RX));
}

// A slim card: its colour edge, the label, the frequency and "MHz" on one line
static void draw_frequency(int32_t y, const char *frequency, bool tx)
{
    const font_t *font = &font_roboto20;
    uint16_t colour = edge_colour(tx);
    int32_t text_y = y + ((FREQ_CARD_H - font->line_height) / 2);

    if (!fb_window_rows(y, y + FREQ_CARD_H)) {
        return;
    }
    card_draw(y, y + FREQ_CARD_H, CARD_RADIUS_SLIM, true, colour);
    font_draw_text(FREQ_IN_X, y + ((FREQ_CARD_H - font_roboto12_bold.line_height) / 2),
                   text(tx ? TEXT_UI_TX : TEXT_UI_RX), &font_roboto12_bold, FONT_ALIGN_LEFT, colour);
    draw_text(FREQ_IN_X + FREQ_TALL_LABEL_X, text_y, frequency, font, FONT_ALIGN_LEFT,
              (tx ? THEME_COLOUR_TEXT_LABEL : THEME_COLOUR_TEXT));
    if (frequency[0] != '-') {
        draw_text(UNIT_RIGHT, y + ((FREQ_CARD_H - FREQ_UNIT_FONT->line_height) / 2), "MHz", FREQ_UNIT_FONT,
                  FONT_ALIGN_RIGHT, THEME_COLOUR_TEXT_DIM);
    }
}

// A taller card (no last heard callers), RX and TX the same: the label and the frequency in the channel's style
// (freq_text.h: its last two digits small) on one line, centred on the card, "MHz" in its top right corner (as the VFO
// screen's: on the line it reached the digits); "--" (receive only) as on a slim card
static void draw_frequency_tall(int32_t y, int32_t h, const char *frequency, bool tx)
{
    const freq_style_t *style = &FREQ_STYLE_CHANNEL;
    uint16_t colour = edge_colour(tx);
    // the digits' ink centred (Saira's digits: 0.6 of its ascent high): the baseline under the middle by half of it
    int32_t baseline = y + (h / 2) + ((style->large->ascent * 3) / 10);

    if (!fb_window_rows(y, y + h)) {
        return;
    }
    card_draw(y, y + h, CARD_RADIUS, true, colour);
    font_draw_text(FREQ_IN_X, baseline - font_roboto12_bold.ascent, text(tx ? TEXT_UI_TX : TEXT_UI_RX),
                   &font_roboto12_bold, FONT_ALIGN_LEFT, colour);
    if (frequency[0] == '-') {
        draw_text(FREQ_IN_X + FREQ_TALL_LABEL_X, baseline - font_roboto20.ascent, frequency, &font_roboto20,
                  FONT_ALIGN_LEFT, THEME_COLOUR_TEXT_LABEL);
        return;
    }
    (void)freq_text_draw(FREQ_IN_X + FREQ_TALL_LABEL_X, baseline - style->large->ascent, frequency, style,
                         (tx ? THEME_COLOUR_TEXT_LABEL : THEME_COLOUR_TEXT));
    draw_text(UNIT_RIGHT, y + 3, "MHz", FREQ_UNIT_FONT, FONT_ALIGN_RIGHT, THEME_COLOUR_TEXT_DIM);
}

void channel_panel_draw(const channel_panel_data_t *data)
{
    static const font_t *const name_fonts[] = {&font_roboto44_bold, &font_roboto32_bold};
    const int32_t x = WIDGET_MARGIN;
    layout_row_t rows[ROWS];

    for (int i = 0; i < ROWS; i++) {
        static const uint8_t removed_by[ROWS] = {CHANNEL_PANEL_ZONE,        0, CHANNEL_PANEL_FREQUENCIES,
                                                 CHANNEL_PANEL_FREQUENCIES, CHANNEL_PANEL_LINE,
                                                 CHANNEL_PANEL_RECENT_ROWS};

        rows[i].height = row_heights[i];
        rows[i].removed = ((data->removed & removed_by[i]) != 0);
    }
    // No last heard callers: their room to the frequencies, RX and TX on taller cards alike; the frequencies hidden
    // too: all of it to the name
    bool tall = false;

    if (data->recent_count == 0) {
        rows[ROW_RECENT].removed = true;
        if (!rows[ROW_RX].removed && data->frequency && data->tx_frequency) {
            tall = true;
            rows[ROW_RX].height += FREQ_TALL_EXTRA;
            rows[ROW_TX].height += FREQ_TALL_EXTRA;
            rows[ROW_NAME].height -= 2 * FREQ_TALL_EXTRA;
        }
    }
    int32_t name_height = layout_column(rows, ROWS, ROW_NAME, ZONE_Y);

    if (data->zone && layout_row_drawn(&rows[ROW_ZONE], 0)) {
        draw_text(x, rows[ROW_ZONE].y, data->zone, &font_roboto17, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT_LABEL);
    }

    if (data->name) {
        card_draw(rows[ROW_NAME].y, rows[ROW_NAME].y + name_height - CARD_GAP, CARD_RADIUS, false, 0);
        layout_text(data->name, name_fonts, 2, IN_X, rows[ROW_NAME].y, FB_WIDTH - (2 * IN_X), name_height - CARD_GAP,
                    THEME_COLOUR_TEXT);
    }

    if (tall) {
        draw_frequency_tall(rows[ROW_RX].y, rows[ROW_RX].height - CARD_GAP, data->frequency, false);
        if (data->scan) {
            scan_card_draw(rows[ROW_TX].y, rows[ROW_TX].height - CARD_GAP, data->scan);
        } else {
            draw_frequency_tall(rows[ROW_TX].y, rows[ROW_TX].height - CARD_GAP, data->tx_frequency, true);
        }
    } else {
        if (data->frequency && !rows[ROW_RX].removed) {
            draw_frequency(rows[ROW_RX].y, data->frequency, false);
        }
        if (data->scan && !rows[ROW_TX].removed) {
            scan_card_draw(rows[ROW_TX].y, FREQ_CARD_H, data->scan);
        } else if (data->tx_frequency && !rows[ROW_TX].removed) {
            draw_frequency(rows[ROW_TX].y, data->tx_frequency, true);
        }
    }

    // The chips: the talk group or tone (its icon, in the accent colour), its detail, then the squelch (or the monitor
    // in the warning colour, #313) or the mode's code (P25: the NAC). An FM channel without a tone: its squelch only
    if (!rows[ROW_LINE].removed && ((data->line_icon < ICONS_COUNT) || data->line_right)) {
        const font_t *font = &font_roboto17;
        int32_t cy = rows[ROW_LINE].y + ((rows[ROW_LINE].height - WIDGET_CHIP_HEIGHT) / 2);
        int32_t cx = WIDGET_SAFE;

        if (data->line_text) {
            cx = chip_draw_icon(cx, cy, data->line_icon, data->line_text, font, THEME_COLOUR_ACCENT, true);
        }
        if (data->line_detail) {
            cx = chip_draw(cx, cy, data->line_detail, font, THEME_COLOUR_TEXT_DIM, false);
        }
        if (data->line_right) {
            bool monitor = data->line_right_squelch && data->line_right_monitor;

            (void)chip_draw_icon(
                cx, cy, data->line_right_squelch ? (monitor ? ICONS_SOUND : ICONS_SQUELCH) : ICONS_COUNT,
                data->line_right, font, monitor ? THEME_COLOUR_WARNING : THEME_COLOUR_TEXT_DIM, monitor);
        }
    }

    // The last heard callers: the chips above are the channel's TX contact, not the caller's talk group, so each row
    // carries its own TG (or "PC"); the newest one's dot in the receive colour. The timeslot is on the status bar.
    for (uint8_t row = 0; !rows[ROW_RECENT].removed && (row < data->recent_count) && (row < CHANNEL_PANEL_RECENT);
         row++) {
        const char *name = data->recent[row];
        const char *detail = data->recent_detail[row];
        const char *when = data->recent_when[row];
        int32_t y = rows[ROW_RECENT].y + (row * RECENT_ROW_HEIGHT);
        int32_t lx = WIDGET_SAFE + 12;
        int32_t right_width;
        int32_t detail_width;
        int32_t name_width;

        if (!name || !fb_window_rows(y - 2, y + RECENT_ROW_HEIGHT)) {
            continue;
        }
        draw_fill_circle(WIDGET_SAFE + 4, y + (font_roboto17.line_height / 2), RECENT_DOT_Q,
                         (row == 0) ? THEME_COLOUR_RX : THEME_COLOUR_TEXT_DIM);
        right_width = when ? font_text_width(&font_roboto14, when) : 0;
        detail_width = detail ? (font_text_width(&font_roboto14, detail) + 8) : 0;
        name_width = (FB_WIDTH - WIDGET_SAFE) - lx - detail_width - ((right_width > 0) ? (right_width + 8) : 0);
        if (name_width > 0) {
            draw_text_fitted(lx, y, name, &font_roboto17, name_width,
                             (row == 0) ? THEME_COLOUR_TEXT : THEME_COLOUR_TEXT_LABEL);
        }
        if (detail) {
            draw_text(lx + name_width + 4, y + 3, detail, &font_roboto14, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT_DIM);
        }
        if (when) {
            draw_text(FB_WIDTH - WIDGET_SAFE, y + 3, when, &font_roboto14, FONT_ALIGN_RIGHT, THEME_COLOUR_TEXT_DIM);
        }
    }
}
