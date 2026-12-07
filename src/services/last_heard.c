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
 * OpenDMR, service: the last heard list. From uiUtilities.c (lastHeardListUpdate(), lastHeardInitList()):
 * there it is a linked list in the UI globals, here a table of entries and their order, behind a critical section
 * because the receivers write it from their tasks while the UI task reads it. Kept in RAM only, as the original.
 */

#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "systime.h"
#include "ui.h"
#include "codeplug.h"
#include "last_heard.h"

static last_heard_entry_t entries[LAST_HEARD_MAX]; // 3 KB
static uint8_t order[LAST_HEARD_MAX];              // entry numbers, the most recent first
static int count;

static void copy_text(char *to, const char *from)
{
    strncpy(to, from, LAST_HEARD_TEXT_SIZE - 1);
    to[LAST_HEARD_TEXT_SIZE - 1] = 0;
}

static void changed(void)
{
    ui_event_t ev = {.type = UI_EVENT_DATA, .what = UI_DATA_LAST_HEARD};

    ui_post(&ev);
}

bool last_heard_is_callsign(const last_heard_entry_t *entry)
{
    return (entry->timeslot == LAST_HEARD_TS_M17) || (entry->timeslot == LAST_HEARD_TS_YSF) ||
           (entry->timeslot == LAST_HEARD_TS_DSTAR) || (entry->timeslot == LAST_HEARD_TS_APRS);
}

uint8_t last_heard_mode(const last_heard_entry_t *entry)
{
    switch (entry->timeslot) {
        case LAST_HEARD_TS_UNKNOWN:
            return CODEPLUG_MODE_P25;
        case LAST_HEARD_TS_NXDN:
            return CODEPLUG_MODE_NXDN;
        case LAST_HEARD_TS_M17:
            return CODEPLUG_MODE_M17;
        case LAST_HEARD_TS_YSF:
            return CODEPLUG_MODE_YSF;
        case LAST_HEARD_TS_DSTAR:
            return CODEPLUG_MODE_DSTAR;
        case LAST_HEARD_TS_APRS:
            return CODEPLUG_MODE_FM;
        default:
            return CODEPLUG_MODE_DMR;
    }
}

// Where the caller is in the order; -1: not there. An ID mode's by its ID, a callsign mode's by its callsign and mode
static int find(uint32_t id, uint8_t mode, const char *callsign)
{
    for (int i = 0; i < count; i++) {
        const last_heard_entry_t *e = &entries[order[i]];

        if (callsign ? ((e->timeslot == mode) && (strcmp(e->text, callsign) == 0))
                     : (!last_heard_is_callsign(e) && (e->id == id))) {
            return i;
        }
    }
    return -1;
}

// The caller's entry to the top of the order (a new one: a free entry, or the oldest one, cleared); its number
static uint8_t to_top(int at)
{
    if (at < 0) {
        if (count < LAST_HEARD_MAX) {
            order[count] = (uint8_t)count;
            count++;
        }
        at = count - 1;
        memset(&entries[order[at]], 0, sizeof(entries[0]));
    }
    uint8_t slot = order[at];

    memmove(&order[1], &order[0], at);
    order[0] = slot;
    return slot;
}

void last_heard_add(uint32_t id, uint32_t tg_or_pc, uint8_t timeslot, const char *text)
{
    taskENTER_CRITICAL();

    uint8_t slot = to_top(find(id, 0, NULL));

    entries[slot].id = id;
    entries[slot].tg_or_pc = tg_or_pc;
    entries[slot].timeslot = timeslot;
    entries[slot].time_ms = systime_get_ms();
    if (text) {
        copy_text(entries[slot].text, text);
    }

    taskEXIT_CRITICAL();
    changed();
}

void last_heard_add_callsign(uint8_t mode, const char *callsign, const char *called)
{
    taskENTER_CRITICAL();

    uint8_t slot = to_top(find(0, mode, callsign));

    entries[slot].timeslot = mode;
    entries[slot].time_ms = systime_get_ms();
    copy_text(entries[slot].text, callsign);
    if (called && called[0]) {
        strncpy(entries[slot].called, called, LAST_HEARD_CALLED_SIZE - 1);
        entries[slot].called[LAST_HEARD_CALLED_SIZE - 1] = 0;
    }

    taskEXIT_CRITICAL();
    changed();
}

uint32_t last_heard_add_aprs(const char *callsign, bool has_location, int32_t latitude_e5, int32_t longitude_e5,
                             const char *text)
{
    uint32_t now = systime_get_ms();
    uint32_t since = UINT32_MAX;

    taskENTER_CRITICAL();
    int at = find(0, LAST_HEARD_TS_APRS, callsign);

    if (at >= 0) {
        since = now - entries[order[at]].time_ms;
    }
    uint8_t slot = to_top(at);
    last_heard_entry_t *e = &entries[slot];

    e->timeslot = LAST_HEARD_TS_APRS;
    e->time_ms = now;
    copy_text(e->text, callsign);
    if (has_location) {
        e->has_location = true;
        e->latitude_e5 = latitude_e5;
        e->longitude_e5 = longitude_e5;
    }
    if (text && text[0]) {
        copy_text(e->talker_alias, text);
    }
    taskEXIT_CRITICAL();
    changed();
    return since;
}

void last_heard_set_talker_alias(uint32_t id, const char *alias)
{
    taskENTER_CRITICAL();

    int at = find(id, 0, NULL);

    if (at >= 0) {
        copy_text(entries[order[at]].talker_alias, alias);
    }
    taskEXIT_CRITICAL();
    if (at >= 0) {
        changed();
    }
}

// The caller's position as an ETSI GPS Info LC or an LRRP report carries it (dmr.c); the entry stays when the call ends
bool last_heard_set_location(uint32_t id, int32_t latitude_e5, int32_t longitude_e5)
{
    taskENTER_CRITICAL();

    int at = find(id, 0, NULL);

    if (at >= 0) {
        entries[order[at]].has_location = true;
        entries[order[at]].latitude_e5 = latitude_e5;
        entries[order[at]].longitude_e5 = longitude_e5;
    }
    taskEXIT_CRITICAL();
    if (at >= 0) {
        changed();
    }
    return at >= 0;
}

void last_heard_clear(void)
{
    taskENTER_CRITICAL();
    count = 0;
    taskEXIT_CRITICAL();
    changed();
}

int last_heard_count(void)
{
    return count;
}

bool last_heard_get(int position, last_heard_entry_t *entry)
{
    bool found;

    taskENTER_CRITICAL();
    found = (position >= 0) && (position < count);
    if (found) {
        *entry = entries[order[position]];
    }
    taskEXIT_CRITICAL();
    return found;
}
