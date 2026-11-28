/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Stephen Bouche. See LICENSE and ATTRIBUTION.md. */
/* gw_supervisor.c -- see gw_supervisor.h. Pure, host-tested. */
#include "gw_supervisor.h"

static void enter(sup_t *s, sup_state_t st, uint32_t now_ms) {
    s->st = st;
    s->t_state = now_ms;
}

/* A counter that moved since the last step proves its RX path is alive. */
static void track(uint32_t cnt, uint32_t now_ms, uint32_t *last, uint32_t *t, bool *seen) {
    if (cnt != *last) {
        *last = cnt;
        *t = now_ms;
        *seen = true;
    }
}

static bool fresh(bool seen, uint32_t t, uint32_t now_ms) {
    return seen && ((uint32_t)(now_ms - t) <= SUP_RX_STALE_MS);
}

static uint16_t faults(const sup_t *s, uint32_t now_ms, const sup_in *in) {
    uint16_t f = 0u;
    if (!in->ign && ((uint32_t)(now_ms - s->t_ign_good) >= SUP_IGN_DEBOUNCE_MS)) { f |= SUP_F_IGN; }
    if (in->bus_off) { f |= SUP_F_BUSOFF; }
    if (!fresh(s->adas_seen, s->t_adas, now_ms) || !fresh(s->car_seen, s->t_car, now_ms)) {
        f |= SUP_F_STALL;
    }
    if (in->fwd_errs != s->fwd_errs) { f |= SUP_F_FWD; }
    return f;
}

enum { COIL_LOW, COIL_MID, COIL_HIGH };
static int coil_class(uint32_t raw) {
    if (raw > SUP_COIL_HIGH_RAW) { return COIL_HIGH; }
    if (raw < SUP_COIL_LOW_RAW) { return COIL_LOW; }
    return COIL_MID;
}

/* With the coils on (or held, under the stuck policy) the sense must read low:
 * high = the relays released and the NC bypass rejoined the bus. */
static uint16_t coil_on_faults(const sup_t *s, uint32_t now_ms, const sup_in *in) {
    if (!s->coil || ((s->st == SUP_ENGAGING) && ((uint32_t)(now_ms - s->t_state) < SUP_COIL_ON_MS))) {
        return 0u;
    }
    int c = coil_class(in->coil_raw);
    if (c == COIL_HIGH) { return SUP_F_DROP; }
    if (c == COIL_MID) { return SUP_F_COIL; }
    return 0u;
}

static void kick(sup_t *s, uint32_t now_ms) {
    s->kick_armed = true;
    s->kick_level = !s->kick_level;
    s->t_kick = now_ms;
    sup_hw_kick(s->kick_level);
}

/* Pre-engage self-test (board SPEC "Coil sense" table), each step one bounded
 * pulse. 0 = pass. Stops at the first wrong reading, so a shorted FET is never
 * pulsed twice and the relays never pull in. */
static uint16_t self_test(sup_t *s, uint32_t now_ms) {
    int c = coil_class(sup_hw_coil_pulse(false, false));
    if (c == COIL_LOW) { return SUP_F_STUCK; }
    if (c == COIL_MID) { return SUP_F_COIL; }
    c = coil_class(sup_hw_coil_pulse(false, true));       /* Q2 only */
    if (c == COIL_LOW) { return SUP_F_Q1; }
    if (c == COIL_MID) { return SUP_F_COIL; }
    kick(s, now_ms);   /* watchdog armed before PB12 ever rises */
    c = coil_class(sup_hw_coil_pulse(true, false));       /* Q1 only */
    if (c == COIL_LOW) { return SUP_F_Q2; }
    if (c == COIL_MID) { return SUP_F_COIL; }
    return 0u;
}

static void start_probe(sup_t *s, uint32_t now_ms, const sup_in *in) {
    s->probe_adas = in->adas_rx;
    s->probe_car = in->car_rx;
    enter(s, SUP_PROBING, now_ms);
}

static void fault(sup_t *s, uint16_t f, uint32_t now_ms) {
    s->fault |= f;
    enter(s, SUP_FAULT, now_ms);
}

/* Outputs, re-asserted every step in a fixed order. Forwarding is switched
 * before the relays, so on a fault it stops before they drop; it only turns on in a
 * later step than the relay (ENGAGING -> ENGAGED), so engage order holds too.
 * The watchdog is armed before the relay energizes and disarmed after it drops. */
static void apply(sup_t *s, uint32_t now_ms) {
    bool relay = (s->st == SUP_ENGAGING) || (s->st == SUP_ENGAGED) ||
                 ((s->st == SUP_PROBING) && ((s->fault & SUP_F_STUCK) == 0u));
    bool probe = s->st == SUP_PROBING;
    if (probe != s->probe_on) {   /* disarmed before forwarding starts */
        s->probe_on = probe;
        sup_hw_probe(probe);
    }
    sup_hw_forward((s->st == SUP_ENGAGED) || (s->st == SUP_PASSTHRU), s->st == SUP_ENGAGED);
    if (relay) {
        if (!s->kick_armed || ((uint32_t)(now_ms - s->t_kick) >= SUP_KICK_MS)) {
            kick(s, now_ms);
        }
        sup_hw_relay(true);
    } else {
        sup_hw_relay(false);
        if (s->kick_armed) {
            s->kick_armed = false;
            sup_hw_kick_release();
        }
    }
    sup_hw_xcvr(s->st != SUP_FAULT);
    /* LED: blink 1 Hz waiting, solid engaged, blink 5 Hz faulted */
    if (relay) {
        sup_hw_led(true);
    } else {
        uint32_t half = (s->fault != 0u) ? 100u : 500u;
        sup_hw_led(((now_ms / half) & 1u) != 0u);
    }
}

void sup_init(sup_t *s, uint32_t now_ms, bool coil_sense) {
    s->st = SUP_WAIT;
    s->fault = 0u;
    s->coil = coil_sense;
    s->probe_on = false;
    s->probe_adas = 0u;
    s->probe_car = 0u;
    s->t_state = now_ms;
    s->adas_rx = 0u;
    s->car_rx = 0u;
    s->fwd_errs = 0u;
    s->t_adas = now_ms;
    s->t_car = now_ms;
    s->adas_seen = false;
    s->car_seen = false;
    s->kick_armed = false;
    s->kick_level = false;
    s->t_kick = now_ms;
    s->t_ign_good = now_ms;
    s->t_ign_low = now_ms;   /* engaging needs SUP_IGN_DEBOUNCE_MS of ignition first */
    apply(s, now_ms);
}

void sup_step(sup_t *s, uint32_t now_ms, const sup_in *in) {
    track(in->adas_rx, now_ms, &s->adas_rx, &s->t_adas, &s->adas_seen);
    track(in->car_rx, now_ms, &s->car_rx, &s->t_car, &s->car_seen);
    if (in->ign) { s->t_ign_good = now_ms; } else { s->t_ign_low = now_ms; }
    uint16_t f = faults(s, now_ms, in);
    switch (s->st) {
        case SUP_WAIT:
            /* nothing forwards yet, so queue errors (heartbeat) aren't a fault here */
            s->fwd_errs = in->fwd_errs;
            f &= (uint16_t)~SUP_F_FWD;
            if ((f == 0u) && ((uint32_t)(now_ms - s->t_state) >= SUP_XCVR_SETTLE_MS) &&
                ((uint32_t)(now_ms - s->t_ign_low) >= SUP_IGN_DEBOUNCE_MS)) {
                uint16_t t = s->coil ? self_test(s, now_ms) : 0u;
                if (t == 0u) {
                    enter(s, SUP_ENGAGING, now_ms);
                } else if ((t == SUP_F_STUCK) && SUP_STUCK_POLICY_PASSTHRU) {
                    s->fault = SUP_F_STUCK;   /* probe with the switches off */
                    start_probe(s, now_ms, in);
                } else {
                    fault(s, t, now_ms);
                }
            }
            break;
        case SUP_ENGAGING:
        case SUP_PROBING:
        case SUP_ENGAGED:
        case SUP_PASSTHRU:
            f |= coil_on_faults(s, now_ms, in);
            if ((s->st == SUP_PROBING) && in->shared) {
                f |= SUP_F_BYPASS;    /* the halves share ids: the bypass is closed */
            }
            if ((s->st == SUP_PROBING) && ((uint32_t)(now_ms - s->t_state) >= SUP_PROBE_MAX_MS)) {
                f |= SUP_F_BYPASS;    /* not proven open in time */
            }
            if (f != 0u) {
                fault(s, f, now_ms);
            } else if ((s->st == SUP_ENGAGING) &&
                       ((uint32_t)(now_ms - s->t_state) >= SUP_RELAY_SETTLE_MS)) {
                start_probe(s, now_ms, in);   /* contacts have moved: prove it */
            } else if ((s->st == SUP_PROBING) &&
                       ((uint32_t)(in->adas_rx - s->probe_adas) >= SUP_PROBE_FRAMES) &&
                       ((uint32_t)(in->car_rx - s->probe_car) >= SUP_PROBE_FRAMES)) {
                enter(s, ((s->fault & SUP_F_STUCK) != 0u) ? SUP_PASSTHRU : SUP_ENGAGED, now_ms);
            } else {
                /* healthy, no transition */
            }
            break;
        default:
            /* SUP_FAULT: latched until power-cycle. Switches released yet the
             * sense reads low: they're stuck (bus split, nobody bridges), so
             * the same stuck policy as before engaging, once (the original
             * fault bits stay; SUP_F_STUCK makes PROBING keep the switches off
             * and pass to SUP_PASSTHRU). */
            if (s->coil && in->ign && ((s->fault & SUP_F_STUCK) == 0u) &&
                ((uint32_t)(now_ms - s->t_state) >= SUP_COIL_ON_MS) &&
                (coil_class(in->coil_raw) == COIL_LOW)) {
                s->fault |= SUP_F_STUCK;
                if (SUP_STUCK_POLICY_PASSTHRU) {
                    s->fwd_errs = in->fwd_errs;   /* an old overflow mustn't refault the probe */
                    start_probe(s, now_ms, in);
                }
            }
            break;
    }
    apply(s, now_ms);
}

bool sup_heartbeat(const sup_t *s) { return s->fault == 0u; }
bool sup_inline(const sup_t *s) { return s->st == SUP_ENGAGED; }

uint32_t sup_ign_mv(uint32_t adc_raw) {
    /* pin mV = raw * 3300 / 4095; VIN_PROT = pin * (100k + 22k) / 22k */
    return (adc_raw * 3300u * 122u) / (4095u * 22u);
}

void sup_probe_clear(sup_probe_t *p) {
    for (uint32_t i = 0u; i < 64u; i++) {
        p->seen[0][i] = 0u;
        p->seen[1][i] = 0u;
    }
    p->shared = false;
}

void sup_probe_rx(sup_probe_t *p, uint32_t side, uint32_t id) {
    uint32_t w = (id >> 5) & 63u;
    uint32_t m = 1u << (id & 31u);
    p->seen[side & 1u][w] |= m;
    if ((p->seen[(side & 1u) ^ 1u][w] & m) != 0u) {
        p->shared = true;
    }
}
