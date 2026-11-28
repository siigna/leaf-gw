/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Stephen Bouche. See LICENSE and ATTRIBUTION.md. */
/* test_gw_supervisor.c -- host tests for the bring-up / fail-open supervisor.
 * Build + run: make test. tools/mutate_supervisor.py proves each test bites.
 *
 * The fake hardware logs every output EDGE as one character, so ordering is a
 * string compare:  T/t xcvr on/off, R/r relays on/off, F forward on
 * (substituting), U forward on (unmodified), f forward off, P/p probe armed /
 * disarmed, K kick edge (WDI driven), X WDI released, and a self-test pulse as
 * a digit, Q1 + 2 x Q2: 0 both off, 2 Q2 only, 1 Q1 only (3 must never appear).
 *
 * It also models the board: the coils conduct only with both switches on (or
 * shorted) and +5V_IGN up; the NC bypass joins the two Chassis CAN halves
 * unless the coils are energized; joined, every frame reaches both controllers.
 */
#include "gw_supervisor.h"
#include <stdio.h>
#include <string.h>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
#define EQ(a,b)  do { long _a=(long)(a),_b=(long)(b); if (_a!=_b){printf("FAIL %s:%d  %s=%ld != %s=%ld\n",__FILE__,__LINE__,#a,_a,#b,_b); fails++; } } while (0)

/* ---- fake hardware ---- */
static char log_[4096];
static size_t nlog;
static bool hw_x, hw_f, hw_sub, hw_r, hw_armed, hw_probe;
static uint32_t now_g, t_relay_on, t_fwd_on, t_xcvr_on, t_probe_on, last_kick, max_kick_gap, kicks;
static uint32_t adas_at_probe, car_at_probe, adas_at_fwd, car_at_fwd;
static bool kick_lvl_ok, last_lvl;
/* board faults */
static bool q1_short, q2_short, no_supply, coil_open, welded;
static uint32_t released_raw, energized_raw;   /* sense counts, coil low side high / low */
static uint32_t mid_raw;        /* nonzero: the sense reads this while running ... */
static char mid_pulse;          /* ... or during this self-test pulse              */
static sup_probe_t probe;

static sup_t S;
static sup_in in;

static void put(char c) { if (nlog + 1u < sizeof log_) { log_[nlog++] = c; log_[nlog] = 0; } }

static bool conducts(bool q1, bool q2) {
    return !no_supply && !coil_open && (q1 || q1_short) && (q2 || q2_short);
}
static uint32_t sense(bool q1, bool q2) {
    if (no_supply) return 0u;                   /* RELAY_COIL_LO sits at 0 V */
    return conducts(q1, q2) ? energized_raw : released_raw;
}

void sup_hw_xcvr(bool on)    { if (on != hw_x) { hw_x = on; put(on ? 'T' : 't'); if (on) t_xcvr_on = now_g; } }
void sup_hw_forward(bool on, bool sub) {
    if (on != hw_f || (on && sub != hw_sub)) {
        hw_f = on; hw_sub = on && sub;
        put(!on ? 'f' : (sub ? 'F' : 'U'));
        if (on) { t_fwd_on = now_g; adas_at_fwd = in.adas_rx; car_at_fwd = in.car_rx; }
    }
}
void sup_hw_relay(bool on)   { if (on != hw_r) { hw_r = on; put(on ? 'R' : 'r'); if (on) t_relay_on = now_g; } }
uint32_t sup_hw_coil_pulse(bool q1, bool q2) {
    char d = (char)('0' + (q1 ? 1 : 0) + (q2 ? 2 : 0));
    put(d);
    CHECK(!hw_r);                               /* never a test pulse with the relays on */
    if (mid_pulse == d) return mid_raw;
    return sense(q1, q2);
}
void sup_hw_probe(bool on) {
    CHECK(!(on && hw_probe));                   /* re-arming would clear the id map */
    if (on == hw_probe) return;
    hw_probe = on; put(on ? 'P' : 'p');
    if (on) { sup_probe_clear(&probe); t_probe_on = now_g; adas_at_probe = in.adas_rx; car_at_probe = in.car_rx; }
}
void sup_hw_kick(bool level) {
    if (hw_armed) {
        uint32_t gap = now_g - last_kick;
        if (gap > max_kick_gap) max_kick_gap = gap;
        if (level == last_lvl) kick_lvl_ok = false;   /* TPS3828 needs an edge */
    }
    hw_armed = true; last_kick = now_g; last_lvl = level; kicks++;
    put('K');
}
void sup_hw_kick_release(void) { hw_armed = false; put('X'); }
void sup_hw_led(bool on) { (void)on; }

static void reset_board(uint32_t t0, bool coil_sense) {
    nlog = 0; log_[0] = 0;
    hw_x = hw_f = hw_sub = hw_r = hw_armed = hw_probe = false;
    max_kick_gap = 0; kicks = 0; kick_lvl_ok = true; last_lvl = false;
    t_relay_on = t_fwd_on = t_xcvr_on = t_probe_on = 0;
    q1_short = q2_short = no_supply = coil_open = welded = false;
    released_raw = 2048u; energized_raw = 10u;   /* ~1.65 V and ~8 mV at PB0 */
    mid_raw = 0u; mid_pulse = 0;
    now_g = t0;
    memset(&in, 0, sizeof in);
    in.ign = true;
    sup_init(&S, now_g, coil_sense);
}
static void reset(uint32_t t0) { reset_board(t0, true); }

/* One frame from each side (ADAS id 0x100, car id 0x200), delivered as the
 * board would: split, each controller sees its own side; joined, both see both. */
static void traffic(bool adas, bool car) {
    bool joined = welded || !conducts(hw_r, hw_r);
    if (adas) {
        in.adas_rx++; if (hw_probe) sup_probe_rx(&probe, 0u, 0x100u);
        if (joined) { in.car_rx++; if (hw_probe) sup_probe_rx(&probe, 1u, 0x100u); }
    }
    if (car) {
        in.car_rx++; if (hw_probe) sup_probe_rx(&probe, 1u, 0x200u);
        if (joined) { in.adas_rx++; if (hw_probe) sup_probe_rx(&probe, 0u, 0x200u); }
    }
}

static void step2(bool adas, bool car) {
    now_g++;
    traffic(adas, car);
    in.shared = probe.shared && hw_probe;
    in.coil_raw = mid_raw ? mid_raw : sense(hw_r, hw_r);
    sup_step(&S, now_g, &in);
    in.bus_off = false;   /* the backend reports bus-off per step */
}

/* advance in 1 ms main-loop steps; a healthy bus has a frame on each side every step */
static void run(uint32_t ms, bool on) { for (uint32_t i = 0; i < ms; i++) step2(on, on); }

/* log with kick edges dropped: the order of the other outputs */
static const char *order(void) {
    static char o[sizeof log_];
    size_t j = 0;
    for (size_t i = 0; i < nlog; i++) if (log_[i] != 'K') o[j++] = log_[i];
    o[j] = 0;
    return o;
}

static void engage(void) {
    reset(1000);
    run(200, true);
    EQ(S.st, SUP_ENGAGED);
}

static void test_bringup_order(void) {
    reset(1000);
    CHECK(strcmp(log_, "T") == 0);               /* transceivers first, nothing else */
    run(200, true);
    EQ(S.st, SUP_ENGAGED);
    /* self-test both off, Q2 only, watchdog armed, Q1 only; then the relays */
    CHECK(strncmp(log_, "T02K1R", 6) == 0);
    CHECK(strcmp(order(), "T021RPpF") == 0);     /* ... probe, and only then forwarding */
    CHECK(t_relay_on - t_xcvr_on >= SUP_XCVR_SETTLE_MS);
    CHECK(t_probe_on - t_relay_on >= SUP_RELAY_SETTLE_MS);
    CHECK(t_fwd_on > t_probe_on);
    CHECK(adas_at_fwd - adas_at_probe >= SUP_PROBE_FRAMES);
    CHECK(car_at_fwd - car_at_probe >= SUP_PROBE_FRAMES);
    CHECK(hw_sub);                               /* substituting forward */
    CHECK(sup_inline(&S) && sup_heartbeat(&S));
    EQ(S.fault, 0);
}

static void test_no_engage_unhealthy(void) {
    /* ignition low (or USB-only power): wait forever, no self-test, relay never energizes */
    reset(1000); in.ign = false; run(2000, true);
    EQ(S.st, SUP_WAIT); CHECK(strcmp(log_, "T") == 0); CHECK(kicks == 0);
    CHECK(sup_heartbeat(&S) && !sup_inline(&S));

    /* no traffic at all (RX counters never move) */
    reset(1000); run(2000, false);
    EQ(S.st, SUP_WAIT); CHECK(strchr(log_, 'R') == NULL);

    /* ADAS-side RX dead, car side alive (counters driven directly: released,
     * the joined bus would reach both controllers) */
    reset(1000);
    for (int i = 0; i < 2000; i++) { now_g++; in.car_rx++; sup_step(&S, now_g, &in); }
    EQ(S.st, SUP_WAIT); CHECK(strchr(log_, 'R') == NULL);

    /* car-side RX dead, ADAS side alive */
    reset(1000);
    for (int i = 0; i < 2000; i++) { now_g++; in.adas_rx++; sup_step(&S, now_g, &in); }
    EQ(S.st, SUP_WAIT); CHECK(strchr(log_, 'R') == NULL);

    /* bus-off every step */
    reset(1000);
    for (int i = 0; i < 2000; i++) { in.bus_off = true; now_g++; traffic(true, true); sup_step(&S, now_g, &in); }
    EQ(S.st, SUP_WAIT); CHECK(strchr(log_, 'R') == NULL);

    /* not before the transceivers settled, even with traffic at once */
    reset(1000); run(SUP_XCVR_SETTLE_MS - 1u, true);
    EQ(S.st, SUP_WAIT); CHECK(!hw_r); CHECK(strcmp(log_, "T") == 0);

    /* heartbeat-queue overflow while waiting is not a fault */
    reset(1000); in.fwd_errs = 5; run(200, true);
    EQ(S.st, SUP_ENGAGED);
}

/* latched: health back for 10 s, still stock, no kicks, no pulses */
static void check_latched(void) {
    uint32_t k = kicks;
    size_t n = nlog;
    in.ign = true; run(10000, true);
    CHECK(S.st == SUP_FAULT && !hw_r && !hw_f && kicks == k && nlog == n);
    CHECK(!sup_heartbeat(&S) && !sup_inline(&S));
}

/* each fault from ENGAGED: stop forwarding, then relays, then disarm, then xcvr off */
static void check_fault(uint16_t bit, const char *what) {
    printf("  fault: %s\n", what);
    CHECK(S.st == SUP_FAULT);
    CHECK((S.fault & bit) != 0u);
    CHECK(strcmp(order(), "T021RPpFfrXt") == 0);
    CHECK(!hw_f && !hw_r && !hw_armed && !hw_x);
    check_latched();
}

static void test_faults(void) {
    engage(); in.ign = false; run(SUP_IGN_DEBOUNCE_MS, true); check_fault(SUP_F_IGN, "ignition low");
    engage(); in.bus_off = true; run(1, true);     check_fault(SUP_F_BUSOFF, "bus-off");
    engage(); in.fwd_errs++; run(1, true);         check_fault(SUP_F_FWD, "TX queue overflow");

    /* ADAS side stops (CAN1 RX ISR dead, or the ADAS unit off): fault within the window */
    engage();
    uint32_t t0 = now_g;
    for (int i = 0; i < 1000 && S.st != SUP_FAULT; i++) step2(false, true);
    CHECK(now_g - t0 <= SUP_RX_STALE_MS + 1u);
    check_fault(SUP_F_STALL, "ADAS-side RX stall");

    engage();
    t0 = now_g;
    for (int i = 0; i < 1000 && S.st != SUP_FAULT; i++) step2(true, false);
    CHECK(now_g - t0 <= SUP_RX_STALE_MS + 1u);
    check_fault(SUP_F_STALL, "car-side RX stall");

    /* relays drop while engaged (coil open, FET or gate dead): the NC bypass is
     * back on the bus, so forwarding stops in the very next pass */
    engage(); coil_open = true; run(1, true);      check_fault(SUP_F_DROP, "coil sense high while engaged");
    engage(); mid_raw = 800u; run(1, true);        check_fault(SUP_F_COIL, "coil sense mid-range while engaged");

    /* a fault while the relay settles: the probe never armed, forwarding never started */
    reset(1000);
    for (int _i = 0; _i < 1000 && (S.st != SUP_ENGAGING); _i++) run(1, true);
    run(SUP_COIL_ON_MS, true);
    in.bus_off = true; run(1, true);
    CHECK(S.st == SUP_FAULT);
    CHECK(strcmp(order(), "T021RrXt") == 0);

    /* a FET switched on but the coils never pulled down: fault, never forward */
    reset(1000); coil_open = true;              /* both-on reads high; pulses still read high */
    for (int _i = 0; _i < 1000 && (S.st == SUP_WAIT); _i++) run(1, true);
    EQ(S.st, SUP_ENGAGING);
    uint32_t te = now_g;
    for (int _i = 0; _i < 1000 && (S.st == SUP_ENGAGING); _i++) run(1, true);
    EQ(S.st, SUP_FAULT); CHECK((S.fault & SUP_F_DROP) != 0u);
    CHECK(now_g - te <= SUP_COIL_ON_MS);         /* confirmed within ~1-2 ms */
    CHECK(strcmp(order(), "T021RrXt") == 0);
    check_latched();
}

/* the self-test: each wrong reading faults with its own bit, before any 'R' */
static void check_selftest(uint16_t bit, const char *ord, const char *what) {
    printf("  self-test: %s\n", what);
    run(200, true);
    CHECK(S.st == SUP_FAULT);
    EQ(S.fault, bit);
    CHECK(strcmp(order(), ord) == 0);
    CHECK(strchr(log_, 'R') == NULL && strchr(log_, '3') == NULL);
    check_latched();
}

static void test_self_test(void) {
    reset(1000); q1_short = true;               check_selftest(SUP_F_Q1, "T02t", "Q1 shorted");
    reset(1000); q2_short = true;               check_selftest(SUP_F_Q2, "T021Xt", "Q2 shorted");
    reset(1000); mid_pulse = '0'; mid_raw = 800u; check_selftest(SUP_F_COIL, "T0t", "both off mid-range");
    reset(1000); mid_pulse = '2'; mid_raw = 800u; check_selftest(SUP_F_COIL, "T02t", "Q2 only mid-range");
    reset(1000); mid_pulse = '1'; mid_raw = 800u; check_selftest(SUP_F_COIL, "T021Xt", "Q1 only mid-range");

    /* the Q1 pulse is driven only with the watchdog armed */
    reset(1000); run(200, true);
    CHECK(strncmp(log_, "T02K1", 5) == 0);

    /* thresholds: just above 1.0 V released, just below 0.3 V pulled down */
    reset(1000); released_raw = SUP_COIL_HIGH_RAW + 1u; energized_raw = SUP_COIL_LOW_RAW - 1u;
    run(200, true); EQ(S.st, SUP_ENGAGED);
    reset(1000); released_raw = SUP_COIL_HIGH_RAW;      /* 1.0 V exactly is not "released" */
    check_selftest(SUP_F_COIL, "T0t", "released reads 1.0 V");
    reset(1000); energized_raw = SUP_COIL_LOW_RAW; q1_short = true;  /* 0.3 V is not "low" */
    check_selftest(SUP_F_COIL, "T02t", "pulled-down reads 0.3 V");
    CHECK(SUP_COIL_HIGH_RAW == 1241u && SUP_COIL_LOW_RAW == 372u);   /* 1.0 V, 0.3 V at 3.3 V / 4095 */
    CHECK(SUP_COIL_SETTLE_US >= 350u && SUP_COIL_SETTLE_US < SUP_COIL_PULSE_MAX_US && SUP_COIL_PULSE_MAX_US <= 500u);
}

static void test_probe(void) {
    /* bypass contacts welded closed: energized, coil sense low, but the ADAS
     * side's id shows on the car side: release, fault, never forward */
    reset(1000); welded = true;
    run(200, true);
    EQ(S.st, SUP_FAULT); EQ(S.fault, SUP_F_BYPASS);
    CHECK(strcmp(order(), "T021RPprXt") == 0);
    CHECK(t_probe_on - t_relay_on >= SUP_RELAY_SETTLE_MS);
    check_latched();

    /* bypass open but one side too quiet to prove it: fault at the deadline */
    reset(1000);
    for (int _i = 0; _i < 1000 && (S.st != SUP_PROBING); _i++) run(1, true);
    uint32_t tp = now_g;
    for (int i = 0; i < 300 && S.st == SUP_PROBING; i++) step2(true, (i % 40) == 0);
    EQ(S.st, SUP_FAULT); EQ(S.fault, SUP_F_BYPASS);
    CHECK(now_g - tp <= SUP_PROBE_MAX_MS);
    CHECK(strcmp(order(), "T021RPprXt") == 0);

    /* each side must deliver SUP_PROBE_FRAMES before forwarding, the quiet one too */
    for (int quiet = 0; quiet < 2; quiet++) {
        reset(1000);
        for (int _i = 0; _i < 1000 && (S.st != SUP_PROBING); _i++) run(1, true);
        for (int i = 0; i < 100 && S.st == SUP_PROBING; i++) step2(quiet != 0 || (i % 5) == 0, quiet == 0 || (i % 5) == 0);
        EQ(S.st, SUP_ENGAGED);
        CHECK(adas_at_fwd - adas_at_probe >= SUP_PROBE_FRAMES);
        CHECK(car_at_fwd - car_at_probe >= SUP_PROBE_FRAMES);
    }

    /* coil drops during the probe: fault at once */
    reset(1000);
    for (int _i = 0; _i < 1000 && (S.st != SUP_PROBING); _i++) run(1, true);
    coil_open = true; run(1, true);
    EQ(S.st, SUP_FAULT); CHECK((S.fault & SUP_F_DROP) != 0u);

    /* the id map itself */
    sup_probe_t p;
    sup_probe_clear(&p);
    sup_probe_rx(&p, 0u, 0x100u); sup_probe_rx(&p, 1u, 0x200u); sup_probe_rx(&p, 1u, 0x101u);
    sup_probe_rx(&p, 0u, 0x7FFu); sup_probe_rx(&p, 1u, 0x000u);
    CHECK(!p.shared);
    sup_probe_rx(&p, 1u, 0x100u);
    CHECK(p.shared);
    sup_probe_clear(&p);
    CHECK(!p.shared);
    sup_probe_rx(&p, 1u, 0x200u); sup_probe_rx(&p, 0u, 0x200u);   /* either direction */
    CHECK(p.shared);
    sup_probe_clear(&p);
    sup_probe_rx(&p, 0u, 0x18DAF100u); sup_probe_rx(&p, 1u, 0x100u);   /* 29-bit folds to 11: reads joined */
    CHECK(p.shared);
}

/* SUP_STUCK_POLICY_PASSTHRU: both off reads low */
static void test_stuck_policy(void) {
    /* both FETs shorted: relays held, the bus split; bypass proven open ->
     * forward unmodified, never energize/kick, never substitute, no heartbeat */
    reset(1000); q1_short = q2_short = true;
    run(200, true);
    EQ(S.st, SUP_PASSTHRU); EQ(S.fault, SUP_F_STUCK);
    CHECK(strcmp(log_, "T0PpU") == 0);           /* no Q pulses, no relay, no kick */
    CHECK(adas_at_fwd - adas_at_probe >= SUP_PROBE_FRAMES);
    CHECK(hw_f && !hw_sub && hw_x && !hw_r && !hw_armed);
    CHECK(!sup_heartbeat(&S) && !sup_inline(&S));
    run(10000, true);
    EQ(S.st, SUP_PASSTHRU); CHECK(hw_f && !hw_sub);
    /* the switches recover (relays released, bypass rejoined): stop forwarding */
    q1_short = false; run(1, true);
    EQ(S.st, SUP_FAULT); CHECK((S.fault & SUP_F_DROP) != 0u);
    CHECK(strcmp(log_, "T0PpUft") == 0);
    check_latched();

    /* ignition drops in passthrough: forwarding stops in that pass */
    reset(1000); q1_short = q2_short = true; run(200, true);
    EQ(S.st, SUP_PASSTHRU);
    in.ign = false; run(SUP_IGN_DEBOUNCE_MS, true);
    EQ(S.st, SUP_FAULT); CHECK((S.fault & SUP_F_IGN) != 0u);
    CHECK(strcmp(log_, "T0PpUft") == 0);

    /* passthrough still faults on the ordinary checks (e.g. TX overflow) */
    reset(1000); q1_short = q2_short = true; run(200, true);
    EQ(S.st, SUP_PASSTHRU);
    in.fwd_errs++; run(1, true);
    EQ(S.st, SUP_FAULT); CHECK(strcmp(log_, "T0PpUft") == 0);

    /* no coil supply: relays released, bypass joined -> stay out */
    reset(1000); no_supply = true;
    run(200, true);
    EQ(S.st, SUP_FAULT); EQ(S.fault, SUP_F_STUCK | SUP_F_BYPASS);
    CHECK(strcmp(log_, "T0Ppt") == 0);           /* never forwarded, never energized */
    check_latched();
}

static void test_stuck_after_release(void) {
    /* both FETs short while engaged, then a fault releases: the sense stays
     * low, so the stuck policy runs: probe with the switches off, bypass open
     * (relays held) -> unmodified passthrough, the original fault kept */
    engage(); q1_short = q2_short = true;
    in.bus_off = true; run(1, true);
    EQ(S.st, SUP_FAULT); EQ(S.fault, SUP_F_BUSOFF);
    run(SUP_COIL_ON_MS + 1u, true);
    EQ(S.fault, SUP_F_BUSOFF | SUP_F_STUCK);
    run(100, true);
    EQ(S.st, SUP_PASSTHRU);
    EQ(S.fault, SUP_F_BUSOFF | SUP_F_STUCK);
    CHECK(strcmp(order(), "T021RPpFfrXtPTpU") == 0);   /* never 'R', never 'F' again */
    CHECK(hw_f && !hw_sub && hw_x && !hw_r && !hw_armed);
    CHECK(!sup_heartbeat(&S) && !sup_inline(&S));
    run(10000, true);
    EQ(S.st, SUP_PASSTHRU); CHECK(!hw_sub);
    /* ignition drops (the coil supply goes with it, relays release onto the
     * rejoined bus): forwarding stops in that pass */
    in.ign = false; no_supply = true; run(SUP_IGN_DEBOUNCE_MS, true);
    EQ(S.st, SUP_FAULT); CHECK((S.fault & SUP_F_IGN) != 0u);
    CHECK(strcmp(order(), "T021RPpFfrXtPTpUft") == 0);
    check_latched();                             /* once: no second probe */

    /* the original fault was a TX overflow: the probe isn't refaulted by it */
    engage(); q1_short = q2_short = true;
    in.fwd_errs++; run(1, true);
    EQ(S.st, SUP_FAULT);
    run(100, true);
    EQ(S.st, SUP_PASSTHRU); EQ(S.fault, SUP_F_FWD | SUP_F_STUCK);

    /* bypass closed (welded) with the switches stuck: stay out, probe once */
    engage(); q1_short = q2_short = true; welded = true;
    in.bus_off = true; run(1, true);
    run(100, true);
    EQ(S.st, SUP_FAULT); EQ(S.fault, SUP_F_BUSOFF | SUP_F_STUCK | SUP_F_BYPASS);
    CHECK(strcmp(order(), "T021RPpFfrXtPTpt") == 0);
    check_latched();

    /* a clean release doesn't set it */
    engage(); in.bus_off = true; run(100, true);
    EQ(S.fault, SUP_F_BUSOFF); EQ(S.st, SUP_FAULT);
    /* nor does USB-only power after an ignition fault (sense 0 V, meaningless) */
    engage(); in.ign = false; no_supply = true; run(100, true);
    EQ(S.fault, SUP_F_IGN);
}

/* ignition debounce: lost only after SUP_IGN_DEBOUNCE_MS continuously low,
 * in the pass it crosses; engaging needs as long continuously high */
static void check_ign_debounce(const char *what) {
    printf("  ignition debounce: %s\n", what);
    sup_state_t st = S.st;
    size_t n = strlen(order());
    in.ign = false; run(1, true); in.ign = true; run(100, true);   /* one noisy sample */
    EQ(S.st, st);
    for (int b = 0; b < 5; b++) {                                   /* bursts < 20 ms */
        in.ign = false; run(SUP_IGN_DEBOUNCE_MS - 1u, true); in.ign = true; run(1, true);
    }
    EQ(S.st, st); CHECK(strlen(order()) == n);
    in.ign = false; run(SUP_IGN_DEBOUNCE_MS - 1u, true);
    EQ(S.st, st); CHECK(hw_f);
    run(1, true);                                                   /* 20 ms: this pass */
    EQ(S.st, SUP_FAULT); CHECK((S.fault & SUP_F_IGN) != 0u);
    CHECK(!hw_f);
    const char *o = order(), *tail = (st == SUP_ENGAGED) ? "frXt" : "ft";
    CHECK(strlen(o) == n + strlen(tail) && strcmp(o + n, tail) == 0);   /* forwarding off first */
}

static void test_ign_debounce(void) {
    engage();                                    check_ign_debounce("ENGAGED");
    reset(1000); q1_short = q2_short = true; run(200, true);
    EQ(S.st, SUP_PASSTHRU);                      check_ign_debounce("PASSTHRU (pre-engage stuck)");
    engage(); q1_short = q2_short = true; in.bus_off = true; run(1, true); run(100, true);
    EQ(S.st, SUP_PASSTHRU);                      check_ign_debounce("PASSTHRU (after a release)");

    /* engage gate: one low sample restarts the 20 ms of continuous ignition */
    reset(1000); run(15, true);
    EQ(S.st, SUP_WAIT); CHECK(strcmp(log_, "T") == 0);   /* settled, but ignition < 20 ms */
    in.ign = false; run(1, true); in.ign = true;
    uint32_t t_low = now_g;
    for (int i = 0; i < 100 && strlen(log_) == 1u; i++) run(1, true);
    EQ(now_g - t_low, SUP_IGN_DEBOUNCE_MS);
    run(200, true); EQ(S.st, SUP_ENGAGED);
    /* from boot: not before 20 ms of ignition */
    reset(1000);
    for (int i = 0; i < 100 && strlen(log_) == 1u; i++) run(1, true);
    EQ(now_g - 1000u, SUP_IGN_DEBOUNCE_MS);
}

static void test_ocelot(void) {
    /* no coil sense: no pulses, sense ignored, the probe still runs */
    reset_board(1000, false); mid_raw = 800u;
    run(200, true);
    EQ(S.st, SUP_ENGAGED);
    CHECK(strcmp(order(), "TRPpF") == 0);
    CHECK(strncmp(log_, "TKR", 3) == 0);         /* watchdog armed before the relay */
    reset_board(1000, false); welded = true; run(200, true);
    EQ(S.st, SUP_FAULT); EQ(S.fault, SUP_F_BYPASS);
}

static void test_kick_cadence(void) {
    /* 1 ms loop: an edge at least every SUP_KICK_MS, alternating level */
    engage(); run(10000, true);
    EQ(S.st, SUP_ENGAGED);
    CHECK(max_kick_gap <= SUP_KICK_MS);
    CHECK(max_kick_gap < 900u);                  /* TPS3828-33 minimum timeout */
    CHECK(kick_lvl_ok);
    CHECK(kicks >= 10000u / SUP_KICK_MS);

    /* a slow 37 ms loop still kicks within one loop period of the deadline */
    engage();
    max_kick_gap = 0;
    for (int i = 0; i < 300; i++) { now_g += 36; step2(true, true); }
    EQ(S.st, SUP_ENGAGED);
    CHECK(max_kick_gap <= SUP_KICK_MS + 37u);

    /* no kicks before the self-test: WDI stays floating (watchdog off) */
    reset(1000); in.ign = false; run(5000, true);
    CHECK(kicks == 0 && !hw_armed);
}

static void test_wrap(void) {
    /* ms counter wraps (49.7 days): no false stall, keeps kicking */
    reset(0xFFFFFF00u);
    run(200, true);
    EQ(S.st, SUP_ENGAGED);
    max_kick_gap = 0;
    run(1000, true);                             /* crosses 0 */
    EQ(S.st, SUP_ENGAGED);
    CHECK(max_kick_gap <= SUP_KICK_MS);

    /* a short ignition dip across the wrap isn't a loss; a long one is */
    reset(0xFFFFFF00u);
    run(200, true);
    EQ(S.st, SUP_ENGAGED);
    while (now_g != 0xFFFFFFF5u) run(1, true);
    in.ign = false; run(SUP_IGN_DEBOUNCE_MS - 1u, true);   /* crosses 0 */
    EQ(S.st, SUP_ENGAGED);
    run(1, true);
    EQ(S.st, SUP_FAULT); EQ(S.fault, SUP_F_IGN);
}

static void test_ign_mv(void) {
    /* 12 V at VIN_PROT -> 12 * 22/122 = 2.164 V at PA1 -> 2685 counts */
    uint32_t mv = sup_ign_mv(2685u);
    CHECK(mv > 11950u && mv < 12050u);
    CHECK(sup_ign_mv(0u) == 0u);
    CHECK(sup_ign_mv(4095u) == 18300u);          /* full scale, no overflow */
    /* threshold: 8 V reads 1790 counts */
    CHECK(sup_ign_mv(1795u) >= SUP_IGN_MIN_MV);
    CHECK(sup_ign_mv(1785u) < SUP_IGN_MIN_MV);
}

int main(void) {
    test_bringup_order();
    test_no_engage_unhealthy();
    test_faults();
    test_self_test();
    test_probe();
    test_stuck_policy();
    test_stuck_after_release();
    test_ign_debounce();
    test_ocelot();
    test_kick_cadence();
    test_wrap();
    test_ign_mv();
    if (fails) { printf("\n%d test(s) FAILED\n", fails); return 1; }
    printf("all supervisor tests passed\n");
    return 0;
}
