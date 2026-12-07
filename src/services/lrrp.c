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
 * OpenDMR, service: LRRP received (lrrp.h). An LRRP document is binary: its ID and its length (uintvars, 7 bits per
 * octet, high bit "more"), then tokens, each a one octet ID and its fields. The documents and tokens are the ones
 * RadioFoundry's dmrLrrp.c sends and aprs_dmr.c ports (request ID 0x22, info time 0x34, result 0x37 / 0x38, position
 * and radius 0x51, direction 0x56, speed 0x6C); the other position tokens (0x54, 0x66, 0x69) as community decoders
 * and captures from MOTOTRBO radios read them. Answers come in pairs of IDs: with (even) or without (odd) a constant
 * data table; the table is not used, the tokens are read the same way.
 *
 * Coordinates: latitude sign-magnitude, 2^31 per 90 degrees; longitude two's complement, 2^32 per 360 degrees (the
 * inverse of aprs_dmr.c raw_coordinate()). A ufloatvar is a uintvar of whole units, then one of 1/128.
 */

#include <string.h>

#include "lrrp.h"

#define DOC_IMMEDIATE_RESPONSE_CDT 0x06u
#define DOC_IMMEDIATE_RESPONSE     0x07u
#define DOC_TRIGGERED_REPORT_CDT   0x0Cu
#define DOC_TRIGGERED_REPORT       0x0Du

#define TOKEN_REQUEST_ID     0x22u // a length, the octets
#define TOKEN_REQUEST_ID_1   0x23u // one octet
#define TOKEN_REQUEST_ID_INT 0x24u // a uintvar
#define TOKEN_INFO_TIME      0x34u // 5 octets: year 14 bits, month 4, day 5, hour 5, minute 6, second 6
#define TOKEN_RESULT         0x37u // a uintvar
#define TOKEN_RESULT_OK      0x38u // no fields
#define TOKEN_CIRCLE_2D      0x51u // latitude, longitude, radius (ufloatvar)
#define TOKEN_CIRCLE_3D      0x54u // latitude, longitude, radius, altitude, altitude accuracy (ufloatvars)
#define TOKEN_DIRECTION      0x56u // one octet, degrees / 2
#define TOKEN_POINT_2D       0x66u // latitude, longitude
#define TOKEN_POINT_3D       0x69u // latitude, longitude, altitude (ufloatvar)
#define TOKEN_SPEED_HOR      0x6Cu // ufloatvar, m/s

typedef struct {
    const uint8_t *d;
    int i, end;
    bool error;
} reader_t;

static uint8_t read_octet(reader_t *r)
{
    if (r->i >= r->end) {
        r->error = true;
        return 0;
    }
    return r->d[r->i++];
}

static uint32_t read_uintvar(reader_t *r)
{
    uint32_t v = 0;

    for (int n = 0; n < 5; n++) {
        uint8_t b = read_octet(r);

        v = (v << 7) | (b & 0x7Fu);
        if ((b & 0x80u) == 0) {
            return v;
        }
    }
    r->error = true; // longer than 32 bits
    return 0;
}

static uint32_t read_u32(reader_t *r)
{
    uint32_t v = 0;

    for (int n = 0; n < 4; n++) {
        v = (v << 8) | read_octet(r);
    }
    return v;
}

// a ufloatvar in 1/128 of its unit (saturated)
static uint32_t read_ufloatvar128(reader_t *r)
{
    uint32_t whole = read_uintvar(r);
    uint32_t fraction = read_uintvar(r) & 0x7Fu;

    return (whole > (UINT32_MAX >> 7)) ? UINT32_MAX : ((whole << 7) | fraction);
}

// a raw coordinate to 1/100000 degree, rounded: n / 2^shift of the full range (9000000 or 36000000)
static int32_t to_e5(int64_t raw, int64_t range_e5, int shift)
{
    int64_t v = raw * range_e5;

    return (int32_t)((v + ((int64_t)1 << (shift - 1))) >> shift); // an arithmetic shift: rounds towards +inf at .5
}

// a position token's coordinates; kept only when both were there (a token cut short leaves the last one)
static void read_position(reader_t *r, lrrp_report_t *out)
{
    uint32_t lat = read_u32(r);
    uint32_t lon = read_u32(r);

    if (r->error) {
        return;
    }
    int32_t lat_e5 = to_e5((int64_t)(lat & 0x7FFFFFFFu), 9000000, 31);

    out->latitude_e5 = ((lat & 0x80000000u) != 0) ? -lat_e5 : lat_e5;
    out->longitude_e5 = to_e5((int64_t)(int32_t)lon, 36000000, 32);
    out->has_position = true;
}

static void read_info_time(reader_t *r, lrrp_report_t *out)
{
    uint64_t t = 0;

    for (int n = 0; n < 5; n++) {
        t = (t << 8) | read_octet(r);
    }
    out->year = (uint16_t)(t >> 26);
    out->month = (uint8_t)((t >> 22) & 0x0Fu);
    out->day = (uint8_t)((t >> 17) & 0x1Fu);
    out->hour = (uint8_t)((t >> 12) & 0x1Fu);
    out->minute = (uint8_t)((t >> 6) & 0x3Fu);
    out->second = (uint8_t)(t & 0x3Fu);
    out->has |= LRRP_HAS_TIME;
}

bool lrrp_decode(const uint8_t *doc, int length, lrrp_report_t *out)
{
    reader_t r = {.d = doc, .i = 0, .end = length, .error = false};

    memset(out, 0, sizeof(*out));
    if ((doc == NULL) || (length <= 0)) {
        return false;
    }
    uint32_t id = read_uintvar(&r);
    uint32_t doc_length = read_uintvar(&r);
    if (r.error) {
        return false;
    }
    if ((id != DOC_IMMEDIATE_RESPONSE_CDT) && (id != DOC_IMMEDIATE_RESPONSE) && (id != DOC_TRIGGERED_REPORT_CDT) &&
        (id != DOC_TRIGGERED_REPORT)) {
        return false;
    }
    out->document = (uint8_t)id;
    // A document shorter than the datagram ends there; a longer one (cut in transit) at the datagram's end. Compared
    // unsigned: a length near 2^32 must not wrap.
    if (doc_length < (uint32_t)(r.end - r.i)) {
        r.end = r.i + (int)doc_length;
    }

    while ((r.i < r.end) && !r.error) {
        uint8_t has = out->has;
        uint8_t token = read_octet(&r);

        switch (token) {
            case TOKEN_REQUEST_ID: {
                uint32_t n = read_uintvar(&r);

                if (r.error || (n > LRRP_REQUEST_ID_MAX) || (n > (uint32_t)(r.end - r.i))) {
                    r.error = true;
                    break;
                }
                memcpy(out->request_id, &r.d[r.i], n);
                out->request_id_length = (uint8_t)n;
                r.i += (int)n;
                break;
            }
            case TOKEN_REQUEST_ID_1:
                out->request_id[0] = read_octet(&r);
                out->request_id_length = 1;
                break;
            case TOKEN_REQUEST_ID_INT: {
                uint32_t v = read_uintvar(&r); // kept as the octets of its value, big endian (as RadioFoundry)

                out->request_id[0] = (uint8_t)(v >> 24);
                out->request_id[1] = (uint8_t)(v >> 16);
                out->request_id[2] = (uint8_t)(v >> 8);
                out->request_id[3] = (uint8_t)v;
                out->request_id_length = 4;
                break;
            }
            case TOKEN_INFO_TIME:
                read_info_time(&r, out);
                break;
            case TOKEN_RESULT:
                out->result = read_uintvar(&r);
                out->has |= LRRP_HAS_RESULT;
                break;
            case TOKEN_RESULT_OK:
                out->result = 0;
                out->has |= LRRP_HAS_RESULT;
                break;
            case TOKEN_CIRCLE_2D:
            case TOKEN_CIRCLE_3D:
                read_position(&r, out);
                out->radius_m = read_ufloatvar128(&r) >> 7;
                out->has |= LRRP_HAS_RADIUS;
                if (token == TOKEN_CIRCLE_3D) {
                    out->altitude_m = read_ufloatvar128(&r) >> 7;
                    (void)read_ufloatvar128(&r); // the altitude's accuracy
                    out->has |= LRRP_HAS_ALTITUDE;
                }
                break;
            case TOKEN_POINT_2D:
            case TOKEN_POINT_3D:
                read_position(&r, out);
                if (token == TOKEN_POINT_3D) {
                    out->altitude_m = read_ufloatvar128(&r) >> 7;
                    out->has |= LRRP_HAS_ALTITUDE;
                }
                break;
            case TOKEN_DIRECTION:
                out->direction = (uint16_t)(read_octet(&r) * 2u);
                out->has |= LRRP_HAS_DIRECTION;
                break;
            case TOKEN_SPEED_HOR:
                out->speed_mps128 = read_ufloatvar128(&r);
                out->has |= LRRP_HAS_SPEED;
                break;
            default:
                // a token we don't know: its length isn't known either, so the reading ends; what came before is kept
                r.i = r.end;
                break;
        }
        if (r.error) {
            out->has = has; // what a token cut short gave is not used (a position read before its end is kept)
        }
    }
    // A token cut short ends the reading; a position read before it is still good.
    if (r.error && !out->has_position) {
        return false;
    }
    return out->has_position || ((out->has & LRRP_HAS_RESULT) != 0);
}

bool lrrp_decode_packet(const dmr_data_rx_t *p, lrrp_report_t *out)
{
    uint32_t src_ip, dst_ip;
    uint16_t port;
    const uint8_t *d;
    int n;

    memset(out, 0, sizeof(*out));
    if (((p->dpf != DMR_DPF_UNCONFIRMED) && (p->dpf != DMR_DPF_CONFIRMED)) || (p->sap != DMR_SAP_IP)) {
        return false;
    }
    if (!dmr_ip_udp_parse(p->data, p->length, &src_ip, &dst_ip, &port, &d, &n) || (port != LRRP_PORT)) {
        return false;
    }
    return lrrp_decode(d, n, out);
}
