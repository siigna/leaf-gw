/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Stephen Bouche. See LICENSE and ATTRIBUTION.md. */
/* gw_engine.c -- see gw_engine.h. Pure, host-tested. */
#include "gw_engine.h"
#include <string.h>

void gw_init(gw_state *s, uint32_t timeout_ms) {
    memset(s, 0, sizeof(*s));
    s->timeout_ms = timeout_ms;
    s->op_command = LEAF_2B0_IDLE;
}

void gw_set_op(gw_state *s, uint32_t now_ms, bool engaged,
               bool brake_active, int pressure, bool accel_active, int command) {
    s->last_op_ms      = now_ms;
    s->engaged         = engaged;
    s->op_brake_active = brake_active;
    s->op_pressure     = pressure;
    s->op_accel_active = accel_active;
    s->op_command      = command;
    s->accel_ms = s->brake_ms = now_ms;
    s->accel_seen = s->brake_seen = true;
}

void gw_on_op_frame(gw_state *s, uint32_t now_ms, uint32_t id, const uint8_t d[8]) {
    if (id == LEAF_ID_ACCEL && leaf_2b0_valid(d)) {
        s->op_command      = leaf_2b0_command(d);
        s->op_accel_active = leaf_2b0_active(d);
        s->accel_ms = now_ms;
        s->accel_seen = true;
    } else if (id == LEAF_ID_BRAKE && leaf_1c3_valid(d)) {
        s->op_pressure     = leaf_1c3_pressure(d);
        s->op_brake_active = leaf_1c3_active(d);
        s->brake_ms = now_ms;
        s->brake_seen = true;
    } else {
        return;
    }
    /* shortcut: a half silent for exactly 2^32 ms (49.7 days) reads as fresh for
     * one timeout; the board loses power with the ignition long before that. */
    uint32_t accel_age = now_ms - s->accel_ms, brake_age = now_ms - s->brake_ms;
    s->last_op_ms = now_ms - (accel_age > brake_age ? accel_age : brake_age);
    s->engaged = s->accel_seen && s->brake_seen && s->op_accel_active;
}

bool gw_op_present(const gw_state *s, uint32_t now_ms) {
    return s->accel_seen && s->brake_seen && ((uint32_t)(now_ms - s->last_op_ms) <= s->timeout_ms);
}

void gw_set_mirror(gw_state *s, bool on) {
    s->mirror = on;
    if (!on) s->mirror_skip = false;       /* the next run starts with a frame */
}

bool gw_mirror_frame(gw_state *s, uint32_t id, const uint8_t in[8], uint8_t out[2]) {
    if (!s->mirror || id != LEAF_ID_ACCEL || !leaf_2b0_valid(in)) return false;
    s->mirror_skip = !s->mirror_skip;
    if (!s->mirror_skip) return false;
    leaf_2f9_from_2b0(in, out);            /* the stock request, whatever goes to the car */
    return true;
}

bool gw_handing_back(const gw_state *s, uint32_t now_ms) {
    return s->ramp && ((uint32_t)(now_ms - s->ramp_ms) <= s->timeout_ms);
}

gw_action gw_on_adas_frame(gw_state *s, uint32_t now_ms,
                           uint32_t id, const uint8_t in[8], uint8_t out[8]) {
    memcpy(out, in, 8);                    /* default: pass through unchanged */
    if (id != LEAF_ID_BRAKE && id != LEAF_ID_ACCEL) return GW_FORWARD;

    leaf_mode_t m = leaf_mode(now_ms, s->last_op_ms, s->engaged, s->timeout_ms);

    if (id == LEAF_ID_BRAKE) {
        if (m == LEAF_PASSTHROUGH) return GW_FORWARD;
        if (!s->icc_active || (uint32_t)(now_ms - s->icc_ms) > s->timeout_ms) return GW_FORWARD;   /* ICC is not controlling */
        if (!leaf_1c3_valid(in)) return GW_FORWARD;   /* don't touch a frame we can't trust */
        int stock_p = leaf_1c3_pressure(in);
        bool stock_a = leaf_1c3_active(in);
        int chosen = leaf_arb_pressure(m, s->op_pressure, s->op_brake_active, stock_p, stock_a);
        if (chosen == stock_p) return GW_FORWARD;     /* stock won (incl. AEB) -> untouched */
        uint8_t counter = in[5] & 0x03;               /* keep the ADAS rolling counter */
        leaf_1c3_encode(out, chosen, chosen > 0, chosen > 0, counter);
        return GW_SUBSTITUTE;
    }

    /* LEAF_ID_ACCEL */
    if (!leaf_2b0_valid(in)) return GW_FORWARD;
    s->icc_active = leaf_2b0_active(in); s->icc_ms = now_ms;
    if (!s->icc_active) { s->ramp = false; return GW_FORWARD; }   /* ICC is not controlling: nothing of ours */
    int stock_c = leaf_2b0_command(in);
    int chosen = leaf_arb_command(m, s->op_command, s->op_accel_active, stock_c);   /* stock_c when passing through */
    if (!gw_handing_back(s, now_ms)) s->ramp = false; /* 0x2B0 stopped for a while: nothing to hand back */
    /* handing back: slowing is dropped at once (as stock itself does), acceleration comes in a step at a time */
    int from = s->ramp_cmd < LEAF_2B0_IDLE ? s->ramp_cmd : LEAF_2B0_IDLE;
    if (s->ramp && chosen == stock_c && stock_c < from - GW_HANDBACK_STEP) {
        chosen = from - GW_HANDBACK_STEP;             /* stock wants more acceleration than one step allows */
    }
    if (chosen == stock_c) {                          /* stock's own request -> untouched */
        s->ramp = false;
        return GW_FORWARD;
    }
    s->ramp = true; s->ramp_cmd = chosen; s->ramp_ms = now_ms;
    uint8_t counter = (in[6] >> 4) & 0x0F;            /* keep the ADAS rolling counter */
    leaf_2b0_encode(out, chosen, true, counter);
    out[3] = in[3];                                   /* keep the stock state field */
    out[4] = (uint8_t)(in[4] | 0x40u);
    return GW_SUBSTITUTE;
}
