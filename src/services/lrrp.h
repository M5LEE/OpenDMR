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

// Motorola LRRP (Location Request / Response Protocol, IPv4 / UDP port 4001) received from other radios: the
// positions in their location reports and responses. Receive only: answering requests is not done here. Pure
// functions: also built on the PC (dmr_soft/c/lrrp_test.c).
#ifndef DM32_LRRP_H
#define DM32_LRRP_H

#include <stdbool.h>
#include <stdint.h>

#include "dmr_data.h"

#define LRRP_PORT           4001u
#define LRRP_REQUEST_ID_MAX 16

// What a report carried besides the position (lrrp_report_t.has)
#define LRRP_HAS_TIME      0x01u
#define LRRP_HAS_RADIUS    0x02u
#define LRRP_HAS_ALTITUDE  0x04u
#define LRRP_HAS_SPEED     0x08u
#define LRRP_HAS_DIRECTION 0x10u
#define LRRP_HAS_RESULT    0x20u

typedef struct {
    uint8_t document;                        // its document ID (0x06 / 0x07, 0x0C / 0x0D)
    bool has_position;                       // a position token was read (the others may still be there without)
    uint8_t has;                             // LRRP_HAS_xxx
    uint8_t request_id[LRRP_REQUEST_ID_MAX]; // the request it answers, as sent
    uint8_t request_id_length;               // 0: none
    uint32_t result;                         // LRRP_HAS_RESULT: the result code (0 success, 0x10 no fix, ...)
    int32_t latitude_e5;                     // 1/100000 degree, + north (position.h)
    int32_t longitude_e5;                    // ... + east
    uint32_t radius_m;                       // LRRP_HAS_RADIUS: the accuracy, whole metres
    uint32_t altitude_m;                     // LRRP_HAS_ALTITUDE: whole metres
    uint32_t speed_mps128;                   // LRRP_HAS_SPEED: horizontal speed in 1/128 m/s
    uint16_t direction;                      // LRRP_HAS_DIRECTION: degrees, 0 north, 90 east (2 degree steps)
    uint16_t year;                           // LRRP_HAS_TIME: the time of the position, UTC
    uint8_t month, day, hour, minute, second;
} lrrp_report_t;

// An LRRP document (the UDP payload): a location report or response read into out; false: another document (a
// request, a start / stop answer) or a malformed one. A token not known ends the reading; what came before is kept.
bool lrrp_decode(const uint8_t *doc, int length, lrrp_report_t *out);

// A received DMR data packet (dmr_data.h): an IPv4 / UDP datagram to port 4001 holding a report, as lrrp_decode()
bool lrrp_decode_packet(const dmr_data_rx_t *p, lrrp_report_t *out);

#endif
