/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Stephen Bouche. See LICENSE and ATTRIBUTION.md. */
/* leaf_gw.h -- pure decision core for the Leaf Chassis CAN longitudinal gateway.
 *
 * Hardware-independent. No CAN driver here. This is the logic the bench and the
 * test suite can prove: decode/encode of the two ADAS request frames, the
 * 0x1C3 checksum, magnitude arbitration (stock emergency braking always wins),
 * and the fail-open mode decision. The firmware forwarding loop and the
 * hardware normally-closed fail-open relay wrap this core; they are integration
 * code, untested, and live in backends/panda/.
 *
 * CONSTANTS ARE PROVISIONAL: the 0x2B0/0x1C3 layouts/scaling are StarPilot's,
 * validated on a 2025 Leaf SV Plus only. Confirm on a 2018-2023 ZE1 with
 * tools/leaf_iccan_check.py (blocker #1) before trusting the numbers.
 */
#ifndef LEAF_GW_H
#define LEAF_GW_H

#include <stdint.h>
#include <stdbool.h>

#define LEAF_ID_ACCEL 0x2B0u   /* propulsion/regen request, ADAS -> VCM      */
#define LEAF_ID_BRAKE 0x1C3u   /* friction-brake request, ADAS -> ABS unit   */

/* 0x2B0 command = T, a 12-bit field: T = (b2 << 4) | (b1 & 0xF), with its inverted
 * copy in b1_hi:b0. Higher T = more deceleration. Values from stock ZE1 logs. */
#define LEAF_2B0_IDLE   2595  /* stock idle / inactive frame (dc 53 a2 .. 03)           */
#define LEAF_2B0_BRAKE  3415  /* stock "friction brake engaged" marker (a8 27 d5 .. 09) */

/* ---- 0x1C3 friction brake ---- */
uint8_t leaf_1c3_checksum(const uint8_t d[8]);      /* (0x01+0xC3+sum d[0..6]) & 0xFF */
bool    leaf_1c3_valid(const uint8_t d[8]);         /* structure + checksum ok   */
int     leaf_1c3_pressure(const uint8_t d[8]);      /* 10-bit, 0.5-count units   */
bool    leaf_1c3_active(const uint8_t d[8]);
void    leaf_1c3_encode(uint8_t d[8], int pressure, bool active, bool brake_mode, uint8_t counter);

/* ---- 0x2B0 propulsion/regen ---- */
bool    leaf_2b0_valid(const uint8_t d[8]);         /* inverse-copy + fixed bytes ok */
int     leaf_2b0_command(const uint8_t d[8]);       /* T (0..4095), higher = more decel */
bool    leaf_2b0_active(const uint8_t d[8]);
/* byte 3 is a stock state field; encode writes 0xAC, the gateway keeps the stock one */
void    leaf_2b0_encode(uint8_t d[8], int command, bool active, uint8_t counter);

/* ---- request copy on V-CAN (0x2F9) ----
 * The car relays each 0x2B0 request onto V-CAN as 0x2F9 (2 bytes, 50 Hz): the
 * request's inverted-T field (0x2B0 byte 1 high nibble : byte 0) followed by
 * that frame's counter nibble, for every second 0x2B0 frame. On 40 stock logs
 * 119,943 of 119,976 0x2F9 frames equal this for a 0x2B0 frame 0 to 2 back (the
 * rest sit where the 0x2B0 log stalls). The ADAS unit drops ICC within 0.2 s
 * when the copy stops matching what it sent (docs/rev-a-first-run.md). */
#define LEAF_ID_MIRROR      0x2F9u
void leaf_2f9_from_2b0(const uint8_t in[8], uint8_t out[2]);

/* ---- gateway heartbeat ----
 * The gateway sends this on its V-CAN port at 50 Hz so openpilot can tell a
 * gateway is installed (fingerprint) and alive (panda rx check) before and while
 * it controls longitudinal. Bytes: 'L' 'G' 'W' version status counter 0 checksum,
 * checksum = (0xFF + sum d[0..6]) & 0xFF. */
#define LEAF_ID_HEARTBEAT   0x5FFu  /* unused on every bus in 37 Leafs' logs (commaCarSegments) */
#define LEAF_HB_VERSION     1u
#define LEAF_HB_PERIOD_MS   20u   /* 50 Hz: older forks fingerprint for only 0.1 s */
#define LEAF_HB_INLINE      0x01u   /* MCU is bridging Chassis CAN (relay engaged)    */
#define LEAF_HB_OP_ACTIVE   0x02u   /* gateway is substituting openpilot's command    */
#define LEAF_HB_MIRROR      0x04u   /* gateway is sending 0x2F9 on its V-CAN port     */
void leaf_hb_encode(uint8_t d[8], uint8_t status, uint8_t counter);
bool leaf_hb_valid(const uint8_t d[8]);

/* ---- fail-open mode ---- */
typedef enum { LEAF_PASSTHROUGH = 0, LEAF_ACTIVE = 1 } leaf_mode_t;
/* ACTIVE only while engaged AND an openpilot command arrived within timeout_ms.
 * Any other case (disengaged, stale command, startup) -> PASSTHROUGH (stock). */
leaf_mode_t leaf_mode(uint32_t now_ms, uint32_t last_op_ms, bool engaged, uint32_t timeout_ms);

/* ---- magnitude arbitration ---- */
/* Brake pressure (0x1C3): higher = more braking. Stock always allowed to win. */
int  leaf_arb_pressure(leaf_mode_t m, int op_press, bool op_active, int stock_press, bool stock_active);
/* Accel (0x2B0): higher T = more deceleration. Whichever asks for more slowing wins,
 * so openpilot never out-accelerates the stock cruise control. */
int  leaf_arb_command(leaf_mode_t m, int op_cmd, bool op_active, int stock_cmd);

#endif
