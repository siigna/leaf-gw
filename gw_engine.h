/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Stephen Bouche. See LICENSE and ATTRIBUTION.md. */
/* gw_engine.h -- platform-agnostic gateway brain.
 *
 * Holds the gateway state and decides, for each frame arriving from the ADAS
 * side, what to emit toward the chassis side. Pure C, no hardware: a backend
 * feeds it frames and carries out its decisions. Host-tested.
 *
 * Substitution keeps the stock frame's rolling counter and only rewrites the
 * controlled fields + checksum (matches comma sdsu / Dala bridge practice), so
 * the injected stream stays lockstep with the ADAS unit's cadence.
 */
#ifndef GW_ENGINE_H
#define GW_ENGINE_H

#include "leaf_gw.h"

typedef struct {
    /* latest openpilot request. last_op_ms is the arrival time of its OLDER
     * half: the request is only as fresh as the staler of 0x2B0 and 0x1C3. */
    uint32_t last_op_ms;
    bool     engaged;
    bool     op_brake_active;   /* openpilot wants friction braking      */
    int      op_pressure;       /* 0x1C3 pressure units                  */
    bool     op_accel_active;   /* openpilot is commanding propulsion     */
    int      op_command;        /* 0x2B0 raw_command                      */
    uint32_t timeout_ms;        /* stale-command fail-open threshold      */
    uint32_t accel_ms, brake_ms;      /* arrival of the last valid 0x2B0 / 0x1C3 */
    bool     accel_seen, brake_seen;
    bool     icc_active;        /* the ADAS unit's last valid 0x2B0 was an active one */
    uint32_t icc_ms;            /* ... and when it arrived                          */
    bool     ramp;              /* handing 0x2B0 back to stock (see GW_HANDBACK_STEP) */
    int      ramp_cmd;          /* the last request we put on the wire           */
    uint32_t ramp_ms;           /* ... and when                                   */
    bool     mirror;            /* sending the ADAS unit its own request as 0x2F9 */
    bool     mirror_skip;       /* 0x2F9 goes out for every other 0x2B0 (50 Hz)   */
} gw_state;

void gw_init(gw_state *s, uint32_t timeout_ms);

/* A complete request, both halves arriving at now_ms (tests, simple backends). */
void gw_set_op(gw_state *s, uint32_t now_ms, bool engaged,
               bool brake_active, int pressure, bool accel_active, int command);

/* Called by the backend for every frame from openpilot's bus: its real 0x2B0
 * and 0x1C3. Other ids and invalid frames are ignored. Each id keeps its own
 * arrival time, and nothing is substituted unless BOTH arrived within
 * timeout_ms: openpilot sends the pair every cycle, so one half going quiet
 * (or invalid) must not be kept alive by the other. */
void gw_on_op_frame(gw_state *s, uint32_t now_ms, uint32_t id, const uint8_t d[8]);

/* True while an openpilot that sends commands is on the bus: both halves seen
 * and the older one within timeout_ms, engaged or not. */
bool gw_op_present(const gw_state *s, uint32_t now_ms);

/* Handing back. While openpilot holds the car slower than ICC's set speed, ICC
 * winds its own request up toward full acceleration (T 2057 against 2777 on the
 * wire in the third engagement). When openpilot stops asking for more slowing,
 * for any reason including going silent, stock's request for ACCELERATION is not
 * passed in one step. The wire drops to the idle request (2595, no slowing) at
 * once, as stock does when it releases its own braking, and from there moves
 * toward stock's request by at most GW_HANDBACK_STEP per 0x2B0 frame (100 Hz):
 * 100 counts/s, the 90th percentile of stock's own moves toward acceleration
 * over 100 ms in 60 fleet logs (99th: 350 counts/s). Only while stock's frame is
 * active: a stock request at or above idle, the brake marker and an ICC that
 * switched off pass at once. openpilot's own requests are not slowed by this.
 * (The first version ramped down from whatever was on the wire, including the
 * 3415 brake marker, which is not a point on the scale: on the fourth drive it
 * asked for strong regen for 6 s after the driver pressed the accelerator.)
 * PROVISIONAL rate. */
#define GW_HANDBACK_STEP 1
bool gw_handing_back(const gw_state *s, uint32_t now_ms);

/* The request copy. While the gateway may substitute 0x2B0, the car's 0x2F9
 * would carry the substituted request back to the ADAS unit, which then drops
 * ICC. So for as long as openpilot is present (or a hand-back is running) the
 * gateway sends the ADAS unit a
 * 0x2F9 built from the ADAS unit's OWN request on the V-CAN port, and the comma
 * blocks the car's. The heartbeat's MIRROR bit tells the comma which of the two
 * is on; the backend must send a heartbeat with the bit set BEFORE
 * gw_set_mirror(true), and one with it clear AFTER gw_set_mirror(false), so the
 * ADAS unit never gets both copies.
 * gw_mirror_frame: for a frame from the ADAS side, true when out[2] is to be
 * sent as 0x2F9 (every other valid 0x2B0 while the mirror is on). */
void gw_set_mirror(gw_state *s, bool on);
bool gw_mirror_frame(gw_state *s, uint32_t id, const uint8_t in[8], uint8_t out[2]);

typedef enum { GW_FORWARD = 0, GW_SUBSTITUTE = 1 } gw_action;

/* Decide what to emit toward the chassis for a frame from the ADAS side.
 * `id` is the frame's CAN id, `in` its 8 bytes. On GW_FORWARD the frame is
 * passed through unchanged (out == in). On GW_SUBSTITUTE, out holds the frame
 * to send instead. Frames other than 0x1C3/0x2B0 always forward.
 * Nothing is substituted unless stock ICC is itself controlling: an inactive
 * 0x2B0 from the ADAS unit passes untouched, and so does 0x1C3 unless an active
 * 0x2B0 arrived within timeout_ms. (Fourth drive: 8 s of openpilot's brake hold
 * over inactive stock frames ended in a malfunction warning on the dash.) */
gw_action gw_on_adas_frame(gw_state *s, uint32_t now_ms,
                           uint32_t id, const uint8_t in[8], uint8_t out[8]);

#endif
