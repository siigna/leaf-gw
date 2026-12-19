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

typedef enum { GW_FORWARD = 0, GW_SUBSTITUTE = 1 } gw_action;

/* Decide what to emit toward the chassis for a frame from the ADAS side.
 * `id` is the frame's CAN id, `in` its 8 bytes. On GW_FORWARD the frame is
 * passed through unchanged (out == in). On GW_SUBSTITUTE, out holds the frame
 * to send instead. Frames other than 0x1C3/0x2B0 always forward. */
gw_action gw_on_adas_frame(const gw_state *s, uint32_t now_ms,
                           uint32_t id, const uint8_t in[8], uint8_t out[8]);

#endif
