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
 * OpenDMR, service: the APRS stations heard (aprs_heard.h).
 */

#include <string.h>

#include "aprs.h"
#include "aprs_heard.h"
#include "aprs_parse.h"
#include "aprs_radio.h"
#include "last_heard.h"
#include "position.h"
#include "ui.h"

static uint32_t taken;         // aprs_radio_heard_n of the last frame taken
static volatile int unread;    // stations new since the last heard screen was opened

static void news(const aprs_packet_t *p, int32_t lat_e5, int32_t lon_e5)
{
    char right[24] = "";
    ui_event_t ev = {.type = UI_EVENT_DATA, .what = UI_DATA_LAST_HEARD}; // the status bar's count

    if (unread < 99) {
        unread++;
    }
    ui_post(&ev);
    if (p->has_position) {
        position_format(right, sizeof(right), lat_e5, lon_e5); // "12.3 km NE", or the coordinates
    }
    ui_notify_banner(p->call, right, p->text, APRS_HEARD_BANNER_MS);
}

void aprs_heard_tick(void)
{
    static uint8_t frame[APRS_DEMOD_FRAME_MAX];
    uint32_t n = aprs_radio_heard_n;

    if (n < taken) { // the receiver started again
        taken = 0;
    }
    if ((n - taken) > APRS_RADIO_HEARD) { // more than the ring holds: the oldest lost
        taken = n - APRS_RADIO_HEARD;
    }
    while (taken < n) {
        uint32_t k = taken % APRS_RADIO_HEARD;
        uint16_t length = aprs_radio_heard_len[k];
        aprs_packet_t p;

        if (length > sizeof(frame)) {
            length = sizeof(frame);
        }
        memcpy(frame, aprs_radio_heard[k], length);
        taken++;
        if ((aprs_radio_heard_n - taken) >= APRS_RADIO_HEARD) {
            continue; // written over while copied
        }
        if (!aprs_parse(frame, length, &p) || aprs_is_own(p.call)) {
            continue;
        }
        int32_t lat_e5 = p.lat_e6 / 10;
        int32_t lon_e5 = p.lon_e6 / 10;

        if (last_heard_add_aprs(p.call, p.has_position, lat_e5, lon_e5, p.text) >= APRS_HEARD_QUIET_MS) {
            news(&p, lat_e5, lon_e5);
        }
    }
}

int aprs_heard_unread(void)
{
    return unread;
}

void aprs_heard_seen(void)
{
    unread = 0;
}
