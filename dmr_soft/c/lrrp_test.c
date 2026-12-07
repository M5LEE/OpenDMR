// LRRP received (src/services/lrrp.c):
//   S=../../src/services; gcc -I$S -o lrrp_test lrrp_test.c $S/lrrp.c
//   $S/aprs_dmr.c $S/dmr_data.c $S/dmr_l2.c $S/crc.c
//   ./lrrp_test
// - the report OpenDMR itself sends (aprs_dmr.c), through the whole DMR packet:
// built, its blocks joined, decoded
// - documents written by hand from the token layout (expected values computed
// apart, in Python)
// - requests, other ports, cut and unknown tokens
// To do: documents captured from MOTOTRBO, Hytera and AnyTone radios.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aprs_dmr.h"
#include "crc.h"
#include "dmr_data.h"
#include "dmr_l2.h"
#include "lrrp.h"

static int failures;

static void check(int ok, const char *what) {
  printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) {
    failures++;
  }
}

static int near(int32_t a, int32_t b) { return abs(a - b) <= 1; }

static int unhex(const char *h, uint8_t *out) {
  int n = 0;
  while (h[0] && h[1]) {
    if (h[0] == ' ') {
      h++;
      continue;
    }
    unsigned v;
    sscanf(h, "%2x", &v);
    out[n++] = (uint8_t)v;
    h += 2;
  }
  return n;
}

// the user data of a built packet: its blocks less the pad and the CRC-32 (as
// sms_test.c)
static int packet_data(const dmr_data_tx_t *tx, uint8_t head[12],
                       uint8_t *out) {
  int h = -1, n = 0;
  for (int i = 0; i < tx->count; i++) {
    if (tx->burst[i].type == DMR_DATA_HEADER) {
      h = i;
    }
  }
  dmr_crc_ccitt_make(tx->burst[h].payload, 0xCCCC, head);
  for (int i = h + 1; i < tx->count; i++) {
    memcpy(&out[n], tx->burst[i].payload, 12);
    n += 12;
  }
  uint32_t c = out[n - 4] | (out[n - 3] << 8) | (out[n - 2] << 16) |
               ((uint32_t)out[n - 1] << 24);
  int pad = ((head[0] & 0x10) ? 16 : 0) | (head[1] & 0x0F);
  check(dmr_crc32(out, n - 4) == c, "the CRC-32 of the blocks");
  return n - 4 - pad;
}

// a document in a received packet (IPv4 / UDP to port, from 2141234 to 2140001)
static bool decode_on_port(const uint8_t *doc, int n, uint16_t port,
                           lrrp_report_t *r) {
  uint8_t ip[256];
  int len = dmr_ip_udp(ip, (int)sizeof(ip), DMR_IP_RADIO(2141234),
                       DMR_IP_RADIO(2140001), 64, port, doc, n);
  dmr_data_rx_t p = {.dpf = DMR_DPF_UNCONFIRMED,
                     .sap = DMR_SAP_IP,
                     .group = false,
                     .dst = 2140001,
                     .src = 2141234,
                     .data = ip,
                     .length = len};
  return lrrp_decode_packet(&p, r);
}

int main(void) {
  uint8_t doc[256], data[512], head[12];
  dmr_data_tx_t tx;
  lrrp_report_t r;
  int n;

  // 1. OpenDMR's own APRS over DMR report: 34.6037 S 58.3816 W, 10 knots, 271
  // degrees
  check(aprs_dmr_build_position(-346037000, -583816000, 10, 271, 222999,
                                2141234, &tx),
        "aprs_dmr report built");
  n = packet_data(&tx, head, data);
  {
    dmr_data_rx_t p = {.dpf = head[0] & 0x0F,
                       .sap = head[1] >> 4,
                       .group = (head[0] & 0x80) != 0,
                       .dst = 222999,
                       .src = 2141234,
                       .data = data,
                       .length = n};
    check(lrrp_decode_packet(&p, &r), "decoded from the DMR packet");
  }
  check(r.document == 0x0D, "a triggered report");
  check(r.has_position && near(r.latitude_e5, -3460370) &&
            near(r.longitude_e5, -5838160),
        "its position");
  check((r.has & LRRP_HAS_RADIUS) && (r.radius_m == 10), "radius 10 m");
  check((r.has & LRRP_HAS_SPEED) && (r.speed_mps128 == 658),
        "10 knots = 5.14 m/s (658/128)");
  check((r.has & LRRP_HAS_DIRECTION) && (r.direction == 270),
        "271 degrees, sent in 2 degree steps");
  check((r.request_id_length == 4) && (r.request_id[3] == 1),
        "request ID 00000001");

  // 2. a triggered report: request ID, info time 2026-12-04 10:20:30, point
  // 2D 38.3452 N 0.4810 W, 270 degrees,
  //    5.5 m/s
  n = unhex(
      "0D 1A 22 04 00000001 34 1fab08a51e 66 36890faf ffa86fc6 56 87 6C 05 40",
      doc);
  check(lrrp_decode(doc, n, &r), "report with a 2D point");
  check(r.has_position && near(r.latitude_e5, 3834520) &&
            near(r.longitude_e5, -48100),
        "38.3452 N 0.4810 W");
  check((r.has & LRRP_HAS_TIME) && (r.year == 2026) && (r.month == 12) &&
            (r.day == 4) && (r.hour == 10) && (r.minute == 20) &&
            (r.second == 30),
        "info time 2026-12-04 10:20:30");
  check((r.direction == 270) && (r.speed_mps128 == (5u * 128u + 64u)),
        "direction and speed");
  check(!(r.has & LRRP_HAS_RADIUS), "no radius in a point");

  // 3. a circle 3D: one octet request ID, 34.6037 S, radius 10 m, altitude 128
  // m, its accuracy 5 m
  n = unhex("0D 12 23 07 54 b136d29b ffa86fc6 0a 00 8100 00 05 00", doc);
  check(lrrp_decode(doc, n, &r), "report with a 3D circle");
  check(r.has_position && near(r.latitude_e5, -3460370) &&
            near(r.longitude_e5, -48100),
        "34.6037 S 0.4810 W");
  check((r.request_id_length == 1) && (r.request_id[0] == 7), "request ID 07");
  check((r.has & LRRP_HAS_ALTITUDE) && (r.altitude_m == 128) &&
            (r.radius_m == 10),
        "altitude 128 m, radius 10 m");

  // 4. an immediate response without a fix: a result, no position
  n = unhex("07 05 22 01 2a 37 10", doc);
  check(lrrp_decode(doc, n, &r), "immediate response, no fix");
  check(!r.has_position && (r.has & LRRP_HAS_RESULT) && (r.result == 0x10),
        "result 0x10, no position");

  // 5. the ends of the ranges: 90 N, 180 W
  n = unhex("0D 09 66 7fffffff 80000000", doc);
  check(lrrp_decode(doc, n, &r) && near(r.latitude_e5, 9000000) &&
            near(r.longitude_e5, -18000000),
        "90 N 180 W");

  // 6. not reports: a request, a start answer, a report to another port
  n = unhex("04 06 22 04 00000001", doc);
  check(!lrrp_decode(doc, n, &r), "an immediate request is not a report");
  n = unhex("0B 07 22 04 00000001 38", doc);
  check(!lrrp_decode(doc, n, &r), "a start answer is not a report");
  n = unhex("0D 09 66 36890faf ffa86fc6", doc);
  check(decode_on_port(doc, n, LRRP_PORT, &r) && r.has_position,
        "port 4001 decoded");
  check(!decode_on_port(doc, n, 4007, &r), "port 4007 not");

  // 7. cut and unknown tokens
  n = unhex("0D 09 66 36890faf ffa8", doc);
  check(!lrrp_decode(doc, n, &r), "a position cut short is no report");
  n = unhex("0D 0C 66 36890faf ffa86fc6 6C 85", doc);
  check(lrrp_decode(doc, n, &r) && r.has_position && !(r.has & LRRP_HAS_SPEED),
        "speed cut short: the position kept");
  n = unhex("0D 0E 66 36890faf ffa86fc6 7E 01 02 56 87", doc);
  check(lrrp_decode(doc, n, &r) && r.has_position &&
            !(r.has & LRRP_HAS_DIRECTION),
        "an unknown token ends the reading, the position kept");
  n = unhex("0D 7F 66 36890faf ffa86fc6", doc);
  check(lrrp_decode(doc, n, &r) && r.has_position,
        "a document length longer than the datagram");
  n = unhex("0D 02 22 10", doc);
  check(!lrrp_decode(doc, n, &r), "a request ID longer than the document");
  check(!lrrp_decode(doc, 0, &r), "empty");

  printf("%s\n", failures ? "FAILED" : "all ok");
  return failures ? 1 : 0;
}
