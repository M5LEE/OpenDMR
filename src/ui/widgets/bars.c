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

#include <stdio.h>
#include "widgets.h"
#include "draw.h"
#include "fonts.h"
#include "battery.h"
#include "datetime.h"
#include "settings.h"
#include "gps.h"
#include "aprs_heard.h"
#include "sms.h"
#include "paint.h"
#include "aprs.h"
#include "ui.h"


// The bars of every screen (widgets.h): at the top the status bar or a title, at the bottom the mode's bar or the soft
// keys. The screens give what is on them; where and how it is drawn is decided here, so a change of the bars' design
// is made in this file only.

// What is drawn on the receive colour: white where it shows on it (3:1), else the darker of the theme's background
// and text (a dark theme's green is light)
static theme_colour_t on_receive(void)
{
    if (theme_contrast(THEME_COLOUR_WHITE, THEME_COLOUR_RX) >= 3.0f) {
        return THEME_COLOUR_WHITE;
    }
    return (theme_contrast(THEME_COLOUR_BACKGROUND, THEME_COLOUR_RX) >= theme_contrast(THEME_COLOUR_TEXT, THEME_COLOUR_RX))
               ? THEME_COLOUR_BACKGROUND
               : THEME_COLOUR_TEXT;
}

static bool locked;

void bars_set_locked(bool on)
{
    locked = on;
}

// Signal bars on the left, then the items (time slot, colour code); GPS, scan icon, time and battery on the right.
// Receiving: the whole bar green; transmitting: red with "TX" (a line under the band was lost next to a light
// theme's dark band). On those fills one colour for everything on them.
void bars_draw_status(const bars_status_t *data)
{
    const font_t *font = &font_roboto17_bold;
    const int32_t text_y = (WIDGET_STATUS_BAR_HEIGHT - font->line_height) / 2;
    bool transmitting = (data->state == BARS_TRANSMITTING) || (data->state == BARS_WARNING); // white on the fill
    bool receiving = (data->state == BARS_RECEIVING);
    theme_colour_t fill = ((data->state == BARS_WARNING) ? THEME_COLOUR_WARNING
                           : (transmitting ? THEME_COLOUR_TX : (receiving ? THEME_COLOUR_RX : THEME_COLOUR_PANEL)));
    theme_colour_t on = (transmitting ? THEME_COLOUR_WHITE : on_receive());
    theme_colour_t text = ((transmitting || receiving) ? on : THEME_COLOUR_PANEL_TEXT);
    theme_colour_t label = ((transmitting || receiving) ? on : THEME_COLOUR_PANEL_LABEL);
    int32_t x = WIDGET_SAFE;
    char buffer[16];

    if (!fb_window_rows(0, WIDGET_STATUS_BAR_HEIGHT + 2)) {
        return;
    }
    band_draw(0, WIDGET_STATUS_BAR_HEIGHT, theme_colour(fill), true); // the bar only: the 2 rows under it the screen's
    draw_fill_rect(0, WIDGET_STATUS_BAR_HEIGHT, FB_WIDTH, 2, THEME_COLOUR_BACKGROUND);

    // No signal bars: every screen shows its signal itself (the S meters, the dual watch's cards, the FM radio's
    // dBm, the GPS satellites); transmitting: the bar red. The time on the far left; the battery on the right (its
    // percentage beside it when there is no clock), then the icons: the items on the left only where they fit
    int32_t right = FB_WIDTH - WIDGET_SAFE; // the bezel may hide the edges (widgets.h)
    int percent = battery_percent();
    bool low = battery_is_low();

    bool has_time = datetime_format_local_time(buffer, sizeof(buffer));

    if (has_time) {
        x = font_draw_text(x, text_y, buffer, &font_roboto17, FONT_ALIGN_LEFT, theme_colour(text)) + 12;
    }

    icons_draw_battery(right - 30, (WIDGET_STATUS_BAR_HEIGHT - 14) / 2, percent, (low ? THEME_COLOUR_WARNING : text),
                       text);
    right -= 30 + 6;

    if (!has_time) {
        snprintf(buffer, sizeof(buffer), "%d%%", percent);
        draw_text(right, text_y, buffer, &font_roboto17, FONT_ALIGN_RIGHT, (low ? THEME_COLOUR_WARNING : label));
        right -= font_text_width(&font_roboto17, buffer) + 8;
    }

    // the GPS on: its pin, dim while it searches, lit with a fix
    if (settings_valid() && (settings.gps >= GPS_MODE_ON)) {
        icons_draw(right - ICONS_WIDTH, (WIDGET_STATUS_BAR_HEIGHT - ICONS_SIZE) / 2, ICONS_LOCATION,
                   (gps_has_fix() ? text : label));
        right -= ICONS_WIDTH + 4;
    }

    // the keypad locked: a padlock in the band's text colour, as the GPS pin and the time (#193: nothing showed it was;
    // the warning colour was too dark on the band)
    if (locked) {
        icons_draw(right - 16, (WIDGET_STATUS_BAR_HEIGHT - ICONS_SIZE) / 2, ICONS_LOCK, text);
        right -= 16 + 4;
    }

    if (data->scanning) {
        icons_draw(right - 18, (WIDGET_STATUS_BAR_HEIGHT - ICONS_SIZE) / 2, ICONS_SCAN, THEME_COLOUR_WARNING);
        right -= ICONS_WIDTH + 4;
    }
    // text messages not read yet: the envelope and how many (sms.h), before the screen's own items
    int unread = sms_unread();
    if (unread > 0) {
        icons_draw(x, (WIDGET_STATUS_BAR_HEIGHT - ICONS_SIZE) / 2, ICONS_MAIL, text);
        x += ICONS_WIDTH + 2;
        snprintf(buffer, sizeof(buffer), "%d", (unread > 99) ? 99 : unread);
        x = font_draw_text(x, text_y, buffer, &font_roboto17_bold, FONT_ALIGN_LEFT, theme_colour(text)) + 10;
    }
    // APRS stations new since the last heard screen was opened: the pin and how many (aprs_heard.h), as the messages
    int stations = aprs_heard_unread();
    if (stations > 0) {
        icons_draw(x, (WIDGET_STATUS_BAR_HEIGHT - ICONS_SIZE) / 2, ICONS_APRS, text);
        x += ICONS_WIDTH + 2;
        snprintf(buffer, sizeof(buffer), "%d", (stations > 99) ? 99 : stations);
        x = font_draw_text(x, text_y, buffer, &font_roboto17_bold, FONT_ALIGN_LEFT, theme_colour(text)) + 10;
    }

    if (data->item1) {
        x = font_draw_text(x, text_y, data->item1, (data->item1_bold ? &font_roboto17_bold : &font_roboto17),
                           FONT_ALIGN_LEFT, theme_colour(text)) +
            10;
    }

    if (data->item2 && ((x + font_text_width(&font_roboto17, data->item2)) <= right)) {
        x = font_draw_text(x, text_y, data->item2, &font_roboto17, FONT_ALIGN_LEFT, theme_colour(label)) + 10;
    }
    // the screen's icon after its items (the FM radio's stereo)
    if (data->has_icon && ((x + ICONS_WIDTH) <= right)) {
        icons_draw(x, (WIDGET_STATUS_BAR_HEIGHT - ICONS_SIZE) / 2, data->icon, text);
    }
}

#define MODE_BOX_HEIGHT 22
// "@" while the APRS beaconing is on (SK1 + 1), at the bottom right, before the right-aligned item
static void draw_aprs_mark(int32_t right, int32_t y)
{
    if (aprs_is_active()) {
        draw_text(right, y, "@", &font_roboto17_bold, FONT_ALIGN_RIGHT, THEME_COLOUR_ACCENT);
    }
}

#define BOTTOM_SHADOW_ROWS 4

// The bottom bar raised over the screen: the card's colour, lighter at its top to darker at its foot, its top row lit,
// a soft shadow over the rows above it (drawn after the screen); its text in the screen's text colours
static void bottom_band(void)
{
    static const int32_t shadow[BOTTOM_SHADOW_ROWS] = {1, 2, 3, 4}; // of FB_ALPHA_OPAQUE, toward the bar
    uint16_t face = theme_card();
    uint16_t white = paint_rgb(0xFFFFFF);
    uint16_t black = paint_rgb(0x000000);

    for (int32_t i = 0; i < BOTTOM_SHADOW_ROWS; i++) {
        fb_blend_span(0, FB_WIDTH, WIDGET_BOTTOM_BAR_TOP - BOTTOM_SHADOW_ROWS + i, black, shadow[i]);
    }
    paint_vgradient(0, WIDGET_BOTTOM_BAR_TOP, FB_WIDTH, FB_HEIGHT - WIDGET_BOTTOM_BAR_TOP, paint_mix(face, white, 40),
                    paint_mix(face, black, 48));
    fb_blend_span(0, FB_WIDTH, WIDGET_BOTTOM_BAR_TOP, white, 6);
}

const char *bars_power_label(int level)
{
    static const char *const labels[] = {"50mW", "500mW", "1W", "2W", "3W", "4W", "5W", "7W", "10W", "+W-"};
    int count = (int)(sizeof(labels) / sizeof(labels[0]));

    return labels[(level < 0) ? 0 : ((level >= count) ? (count - 1) : level)];
}

void bars_draw_mode(const bars_mode_t *data)
{
    const int32_t bar_top = WIDGET_BOTTOM_BAR_TOP + 2;
    const int32_t bar_height = FB_HEIGHT - bar_top;
    const font_t *font = &font_roboto17;
    const int32_t text_y = bar_top + ((bar_height - font->line_height) / 2);
    int32_t x = WIDGET_SAFE;

    if (!fb_window_rows(WIDGET_BOTTOM_BAR_TOP - BOTTOM_SHADOW_ROWS, FB_HEIGHT)) {
        return;
    }
    bottom_band();

    if (data->mode) {
        // the mode on its box (card.c: the accent colour, one width for all modes)
        x = mode_box_draw(x, bar_top + ((bar_height - MODE_BOX_HEIGHT) / 2), MODE_BOX_HEIGHT, data->mode,
                          &font_roboto17_bold) +
            12;
    }

    if (data->item1) {
        int32_t widest = x + font_text_width(font, "500mW") + 12;
        x = font_draw_text(x, text_y, data->item1, font, FONT_ALIGN_LEFT, theme_colour(THEME_COLOUR_TEXT)) + 12;
        if (data->item2_fixed && (x < widest)) {
            x = widest;
        }
    }

    if (data->item2) {
        draw_text(x, text_y, data->item2, font, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT_LABEL);
    }

    int32_t right = FB_WIDTH - WIDGET_MARGIN;

    if (data->right) {
        draw_text(right, text_y, data->right, font, FONT_ALIGN_RIGHT, THEME_COLOUR_TEXT_LABEL);
        right -= font_text_width(font, data->right) + 10;
    }
    draw_aprs_mark(right, text_y);
}

void bars_draw_message(const char *message, theme_colour_t colour)
{
    const int32_t bar_top = WIDGET_BOTTOM_BAR_TOP + 2;
    const font_t *font = &font_roboto17;

    if (!fb_window_rows(WIDGET_BOTTOM_BAR_TOP - BOTTOM_SHADOW_ROWS, FB_HEIGHT)) {
        return;
    }
    bottom_band();
    draw_text(FB_WIDTH / 2, bar_top + ((FB_HEIGHT - bar_top - font->line_height) / 2), message, font,
              FONT_ALIGN_CENTER, colour);
}

void bars_draw_keys(const char *left, const char *right)
{
    const int32_t bar_top = WIDGET_BOTTOM_BAR_TOP + 2;
    const int32_t bar_height = FB_HEIGHT - bar_top;
    const font_t *font = &font_roboto17_bold;
    const int32_t text_y = bar_top + ((bar_height - font->line_height) / 2);

    if (!fb_window_rows(WIDGET_BOTTOM_BAR_TOP - BOTTOM_SHADOW_ROWS, FB_HEIGHT)) {
        return;
    }
    bottom_band();

    if (left) {
        draw_text(WIDGET_MARGIN, text_y, left, font, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT);
    }

    int32_t edge = FB_WIDTH - WIDGET_MARGIN;

    if (right) {
        draw_text(edge, text_y, right, font, FONT_ALIGN_RIGHT, THEME_COLOUR_TEXT);
        edge -= font_text_width(font, right) + 12;
    }
    draw_aprs_mark(edge, text_y);
}

#define TITLE_X           (WIDGET_SAFE + 6) // as the list rows' text (list_view.c)
#define TITLE_TILE_WIDTH  24
#define TITLE_TILE_HEIGHT 22
#define TITLE_TILE_RADIUS WIDGET_CORNER

// The title bar: the title (after the icon of the menu item that opened the screen: ui_title_icon()), the position on
// the right
void bars_draw_title(const char *title, const char *position)
{
    const font_t *font = &font_roboto17_bold;
    const int32_t text_y = (WIDGET_STATUS_BAR_HEIGHT - font->line_height) / 2;
    int32_t x = TITLE_X;
    uint8_t icon = ui_title_icon();

    if (!fb_window_rows(0, WIDGET_STATUS_BAR_HEIGHT + 2)) {
        return;
    }
    band_draw(0, WIDGET_STATUS_BAR_HEIGHT, theme_colour(THEME_COLOUR_PANEL), true);    // the panel, no line
    draw_fill_rect(0, WIDGET_STATUS_BAR_HEIGHT, FB_WIDTH, 2, THEME_COLOUR_BACKGROUND); // as the status bar: 32 rows

    if (icon < ICONS_COUNT) { // the item's tile, a size smaller than the rows'
        x = tile_draw(x - 2, (WIDGET_STATUS_BAR_HEIGHT - TITLE_TILE_HEIGHT) / 2, TITLE_TILE_WIDTH, TITLE_TILE_HEIGHT,
                      TITLE_TILE_RADIUS, (icons_id_t)icon) +
            8;
    }
    if (title) {
        draw_text(x, text_y, title, font, FONT_ALIGN_LEFT, THEME_COLOUR_PANEL_TEXT);
    }
    if (position) {
        draw_text(FB_WIDTH - WIDGET_SAFE - 4, text_y, position, &font_roboto17, FONT_ALIGN_RIGHT,
                  THEME_COLOUR_PANEL_LABEL);
    }
}
