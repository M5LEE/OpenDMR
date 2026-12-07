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
 * OpenDMR, app: an APRS station's details (aprs_station.h).
 */

#include <stdio.h>
#include <string.h>

#include "aprs_station.h"
#include "last_heard.h"
#include "last_heard_format.h"
#include "list_screen.h"
#include "position.h"
#include "text.h"
#include "widgets.h"

#define REFRESH_MS   10000 // "3 min" moves on
#define COMPASS_H    80
#define GAP          4

static char current[LAST_HEARD_TEXT_SIZE]; // the station shown, by its callsign
static last_heard_entry_t entry;           // its entry (not on the UI task's stack)

// The station's entry, its place among the list's APRS stations (0 ..) and how many there are; false: gone
static bool find(int *place, int *total)
{
    static last_heard_entry_t e;
    bool found = false;

    *total = 0;
    for (int i = 0; last_heard_get(i, &e); i++) {
        if (e.timeslot != LAST_HEARD_TS_APRS) {
            continue;
        }
        if (!found && (strcmp(e.text, current) == 0)) {
            entry = e;
            *place = *total;
            found = true;
        }
        (*total)++;
    }
    return found;
}

// The list's APRS station at place (0 ..) shown instead
static void show(int place)
{
    static last_heard_entry_t e;
    int n = 0;

    for (int i = 0; last_heard_get(i, &e); i++) {
        if ((e.timeslot == LAST_HEARD_TS_APRS) && (n++ == place)) {
            memcpy(current, e.text, sizeof(current));
            return;
        }
    }
}

static void enter(void *arg)
{
    if (arg) {
        strncpy(current, (const char *)arg, sizeof(current) - 1);
        current[sizeof(current) - 1] = 0;
    }
    ui_timer_start(REFRESH_MS);
}

static bool handle(const ui_event_t *ev)
{
    int place = 0;
    int total = 0;

    if (ev->type == UI_EVENT_TIMER) {
        ui_timer_start(REFRESH_MS);
        return true;
    }
    if (ev->type == UI_EVENT_DATA) {
        return (ev->what & (UI_DATA_LAST_HEARD | UI_DATA_GPS)) != 0; // a new packet, our position
    }
    if ((ev->type == UI_EVENT_KEY_PRESS) || (ev->type == UI_EVENT_KEY_REPEAT)) {
        if (((ev->key == UI_KEY_UP) || (ev->key == UI_KEY_DOWN)) && find(&place, &total)) {
            int next = place + ((ev->key == UI_KEY_UP) ? -1 : 1);

            if ((next >= 0) && (next < total)) {
                show(next);
            }
            return true;
        }
    }
    list_handle_back(ev);
    return false;
}

static void draw(void)
{
    int place = 0;
    int total = 0;
    char position[16];
    char value[40];
    int32_t y = LIST_VIEW_TOP;
    uint32_t metres;
    uint16_t bearing;

    bars_draw_keys(NULL, text(TEXT_UI_BACK));
    if (!find(&place, &total)) { // gone from the list (cleared, or pushed out)
        bars_draw_title(current, NULL);
        list_view_draw_text(text(TEXT_LIST_EMPTY), NULL, THEME_COLOUR_TEXT_DIM);
        return;
    }
    snprintf(position, sizeof(position), "%d/%d", place + 1, total);
    bars_draw_title(current, position);

    if (entry.has_location && position_from_own(entry.latitude_e5, entry.longitude_e5, &metres, &bearing)) {
        char distance[16];

        position_format_metres(distance, sizeof(distance), metres, false);
        snprintf(value, sizeof(value), "%s  %u\xC2\xB0", position_direction(bearing), (unsigned)bearing); // "SE  135°"
        compass_card_draw(y, COMPASS_H, bearing, distance, value);
        y += COMPASS_H + GAP;
    }

    list_view_row_t row = {.icon = ICONS_COUNT};

    last_heard_format_elapsed(&entry, ui_frame_ms(), value, sizeof(value));
    row.name = text(TEXT_APRS_HEARD);
    row.value = value;
    list_view_draw_row_at(y, &row, true);
    y += LIST_VIEW_ROW_HEIGHT;
    if (entry.has_location) {
        position_format_coordinates(value, sizeof(value), entry.latitude_e5, entry.longitude_e5, true);
        row.name = text(TEXT_LOCATION);
        list_view_draw_row_at(y, &row, true);
        y += LIST_VIEW_ROW_HEIGHT;
        position_locator(value, entry.latitude_e5, entry.longitude_e5);
        row.name = text(TEXT_UI_GRID);
        list_view_draw_row_at(y, &row, true);
        y += LIST_VIEW_ROW_HEIGHT;
    }
    if (entry.talker_alias[0]) { // its comment or status
        note_card_draw(y + GAP, WIDGET_BOTTOM_BAR_TOP - GAP, entry.talker_alias);
    }
}

const ui_screen_t aprs_station_screen = {
    .enter = enter,
    .handle = handle,
    .draw = draw,
};
