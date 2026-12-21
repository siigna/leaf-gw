/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Stephen Bouche. See LICENSE and ATTRIBUTION.md. */
/* test_leaf_gw.c -- host unit tests for the gateway decision core.
 * Build + run:  make test   (or: cc -Wall -Wextra leaf_gw.c test_leaf_gw.c -o t && ./t)
 *
 * Golden CAN payloads are from StarPilot's opendbc test vectors (2025 Leaf SV
 * Plus). They prove our decode/encode/checksum logic is self-consistent and
 * matches that fork. They do NOT prove the layout is right for a 2018-2023 ZE1 --
 * that is blocker #1, confirmed separately with tools/leaf_iccan_check.py.
 */
#include "leaf_gw.h"
#include "gw_engine.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
#define EQ(a,b)  do { long _a=(long)(a),_b=(long)(b); if (_a!=_b){printf("FAIL %s:%d  %s=%ld != %s=%ld\n",__FILE__,__LINE__,#a,_a,#b,_b); fails++; } } while (0)

/* golden vectors: stock ZE1 frames (public US route, SHIOKAZE's JDM e+) */
static const uint8_t IDLE_1C3[8] = {0x00,0x00,0x00,0x00,0x64,0x00,0xFF,0x27};
static const uint8_t IDLE_2B0[8] = {0xdc,0x53,0xa2,0xac,0x1b,0x00,0x0e,0x03}; /* T 2595: idle / inactive */
static const uint8_t PARK_2B0[8] = {0xdc,0x53,0xa2,0x8c,0x1b,0x00,0x0e,0x03}; /* same, byte-3 state 0x8c (Park) */
static const uint8_t BRK_2B0[8]  = {0xa8,0x27,0xd5,0xac,0x5b,0x00,0x0e,0x09}; /* T 3415: friction-brake marker */
static const uint8_t A_2B0[8]    = {0xff,0x60,0x90,0xac,0x5b,0x00,0x0e,0x03}; /* T 2304 (~+0.6 m/s^2) */

static void test_1c3(void) {
    CHECK(leaf_1c3_valid(IDLE_1C3));
    EQ(leaf_1c3_checksum(IDLE_1C3), 0x27);
    EQ(leaf_1c3_pressure(IDLE_1C3), 0);
    CHECK(!leaf_1c3_active(IDLE_1C3));

    /* encode idle must reproduce the golden frame */
    uint8_t d[8];
    leaf_1c3_encode(d, 0, false, false, 0);
    CHECK(memcmp(d, IDLE_1C3, 8) == 0);

    /* round-trip arbitrary values */
    for (int p = 0; p <= 1023; p += 37) {
        leaf_1c3_encode(d, p, true, true, 2);
        CHECK(leaf_1c3_valid(d));
        EQ(leaf_1c3_pressure(d), p);
        CHECK(leaf_1c3_active(d));
        EQ(d[5] & 0x03, 2);               /* counter preserved */
        CHECK((d[5] & 0x04) != 0);        /* brake_mode preserved */
    }
    /* a corrupted checksum must fail validation */
    leaf_1c3_encode(d, 100, true, false, 0); d[7] ^= 0xFF;
    CHECK(!leaf_1c3_valid(d));
}

static void test_2b0(void) {
    CHECK(leaf_2b0_valid(IDLE_2B0)); EQ(leaf_2b0_command(IDLE_2B0), LEAF_2B0_IDLE); CHECK(!leaf_2b0_active(IDLE_2B0));
    CHECK(leaf_2b0_valid(PARK_2B0)); EQ(leaf_2b0_command(PARK_2B0), LEAF_2B0_IDLE);
    CHECK(leaf_2b0_valid(BRK_2B0));  EQ(leaf_2b0_command(BRK_2B0), LEAF_2B0_BRAKE); CHECK(leaf_2b0_active(BRK_2B0));
    CHECK(leaf_2b0_valid(A_2B0));    EQ(leaf_2b0_command(A_2B0), 2304);

    uint8_t d[8];
    leaf_2b0_encode(d, LEAF_2B0_IDLE, false, 0);  CHECK(memcmp(d, IDLE_2B0, 8) == 0);
    leaf_2b0_encode(d, LEAF_2B0_BRAKE, true, 0);  CHECK(memcmp(d, BRK_2B0, 8) == 0);
    leaf_2b0_encode(d, 2304, true, 0);            CHECK(memcmp(d, A_2B0, 8) == 0);

    /* consecutive stock frames stay a few counts apart, incl. across the 0x900
     * boundary where the old V reading jumped ~510 (SHIOKAZE's vectors) */
    static const uint8_t X[][8] = {
        {0xfd,0x62,0x90,0xac,0x5b,0x00,0x5e,0x03}, {0x00,0x7f,0x8f,0xac,0x5b,0x00,0x6e,0x06},   /* 2306 -> 2303 */
        {0x3f,0x60,0x9c,0xac,0x5b,0x00,0xae,0x06}, {0x42,0x6d,0x9b,0xac,0x5b,0x00,0xbe,0x03},   /* regen 2496 -> 2493 */
        {0x45,0x6a,0x9b,0xac,0x5b,0x00,0xce,0x03}, {0x48,0x67,0x9b,0xac,0x5b,0x00,0xde,0x03},
        {0x4b,0x64,0x9b,0xac,0x5b,0x00,0xee,0x03},                                               /* ... 2484 */
    };
    static const int XT[] = {2306, 2303, 2496, 2493, 2490, 2487, 2484};
    for (unsigned i = 0; i < sizeof XT / sizeof XT[0]; i++) { CHECK(leaf_2b0_valid(X[i])); EQ(leaf_2b0_command(X[i]), XT[i]); }

    for (int c = 0; c <= 4095; c += 37) {
        leaf_2b0_encode(d, c, true, 0);
        CHECK(leaf_2b0_valid(d));
        EQ(leaf_2b0_command(d), c);
        CHECK(leaf_2b0_active(d));
    }
}

static void test_heartbeat(void) {
    uint8_t d[8];
    static const uint8_t HB[8] = {'L','G','W',1,0x03,0x05,0x00,0xF2};  /* 0xFF+0x4C+0x47+0x57+1+3+5 */
    leaf_hb_encode(d, LEAF_HB_INLINE | LEAF_HB_OP_ACTIVE, 0x15);       /* counter is 4-bit */
    CHECK(memcmp(d, HB, 8) == 0); CHECK(leaf_hb_valid(d));
    d[4] ^= 0x02; CHECK(!leaf_hb_valid(d));
}

static void test_mode(void) {
    EQ(leaf_mode(1000, 990, true, 50), LEAF_ACTIVE);       /* fresh command */
    EQ(leaf_mode(1000, 940, true, 50), LEAF_PASSTHROUGH);  /* stale > 50ms */
    EQ(leaf_mode(1000, 990, false, 50), LEAF_PASSTHROUGH); /* disengaged */
    EQ(leaf_mode(1000, 1000, true, 50), LEAF_ACTIVE);      /* zero age */
}

static void test_arbitration(void) {
    /* passthrough, or openpilot inactive: always the stock value */
    EQ(leaf_arb_pressure(LEAF_PASSTHROUGH, 500, true, 0, false), 0);
    EQ(leaf_arb_command(LEAF_PASSTHROUGH, 2700, true, LEAF_2B0_IDLE), LEAF_2B0_IDLE);
    EQ(leaf_arb_command(LEAF_ACTIVE, 2700, false, 2304), 2304);

    /* 0x2B0: whichever asks for more slowing (higher T) goes out */
    EQ(leaf_arb_command(LEAF_ACTIVE, 2780, true, LEAF_2B0_IDLE), 2780);            /* op regen vs stock idle */
    EQ(leaf_arb_command(LEAF_ACTIVE, 2600, true, 2400), 2600);                     /* op slows a stock that accelerates */
    EQ(leaf_arb_command(LEAF_ACTIVE, LEAF_2B0_BRAKE, true, 2600), LEAF_2B0_BRAKE); /* op brakes harder than stock regens */
    EQ(leaf_arb_command(LEAF_ACTIVE, 2600, true, 2780), 2780);                     /* stock regens harder */
    EQ(leaf_arb_command(LEAF_ACTIVE, 2300, true, LEAF_2B0_BRAKE), LEAF_2B0_BRAKE); /* stock brakes vs accelerating op */

    /* openpilot never out-accelerates stock: not against a cruising, idle or accelerating stock */
    EQ(leaf_arb_command(LEAF_ACTIVE, 2396, true, 2560), 2560);
    EQ(leaf_arb_command(LEAF_ACTIVE, 2300, true, LEAF_2B0_IDLE), LEAF_2B0_IDLE);
    EQ(leaf_arb_command(LEAF_ACTIVE, 2300, true, 2400), 2400);
    EQ(leaf_arb_command(LEAF_ACTIVE, 2400, true, 2300), 2400);                     /* ... and can ask for less than stock */

    /* no jump when the winner changes: with openpilot's request fixed, a stock request moving
     * one count moves the output by at most one count, across the whole range. (The old rule
     * switched to openpilot's value when stock crossed a fixed ~0 m/s^2 line.) */
    for (int op = 2272; op <= LEAF_2B0_BRAKE; op += 127)
        for (int stock = 2200; stock < LEAF_2B0_BRAKE; stock++) {
            int d = leaf_arb_command(LEAF_ACTIVE, op, true, stock + 1) - leaf_arb_command(LEAF_ACTIVE, op, true, stock);
            CHECK(d == 0 || d == 1);
        }

    /* 0x1C3 pressure: the same rule */
    EQ(leaf_arb_pressure(LEAF_ACTIVE, 50, true, 0, false), 50);
    EQ(leaf_arb_pressure(LEAF_ACTIVE, 50, true, 300, true), 300);                  /* AEB pressure wins */
    EQ(leaf_arb_pressure(LEAF_ACTIVE, 300, true, 50, true), 300);
}

/* stock ICC controlling: an active 0x2B0 from the ADAS unit at t (idle request) */
static void icc_on(gw_state *s, uint32_t t) {
    uint8_t in[8], out[8];
    leaf_2b0_encode(in, LEAF_2B0_IDLE, true, 0);
    (void)gw_on_adas_frame(s, t, LEAF_ID_ACCEL, in, out);
}

static void test_engine(void) {
    gw_state s;
    uint8_t out[8];

    /* disengaged -> brake frame forwarded untouched */
    gw_init(&s, 50);
    gw_set_op(&s, 1000, false, false, 0, false, 0);
    CHECK(gw_on_adas_frame(&s, 1000, LEAF_ID_BRAKE, IDLE_1C3, out) == GW_FORWARD);
    CHECK(memcmp(out, IDLE_1C3, 8) == 0);

    /* engaged, op wants comfort braking, stock idle -> substitute op pressure */
    gw_init(&s, 50);
    gw_set_op(&s, 1000, true, true, 200, false, 0);
    CHECK(gw_on_adas_frame(&s, 1000, LEAF_ID_BRAKE, IDLE_1C3, out) == GW_FORWARD);   /* ICC not seen active: untouched */
    CHECK(memcmp(out, IDLE_1C3, 8) == 0);
    icc_on(&s, 1000);
    gw_set_op(&s, 1040, true, true, 200, false, 0);
    CHECK(gw_on_adas_frame(&s, 1051, LEAF_ID_BRAKE, IDLE_1C3, out) == GW_FORWARD);   /* the active 0x2B0 is 51 ms old */
    icc_on(&s, 1040);
    CHECK(gw_on_adas_frame(&s, 1040, LEAF_ID_ACCEL, IDLE_2B0, out) == GW_FORWARD);   /* ICC switches off */
    CHECK(gw_on_adas_frame(&s, 1041, LEAF_ID_BRAKE, IDLE_1C3, out) == GW_FORWARD);   /* ... and takes 0x1C3 with it */
    CHECK(memcmp(out, IDLE_1C3, 8) == 0);
    icc_on(&s, 1042);
    CHECK(gw_on_adas_frame(&s, 1042, LEAF_ID_BRAKE, IDLE_1C3, out) == GW_SUBSTITUTE);
    CHECK(leaf_1c3_valid(out));
    EQ(leaf_1c3_pressure(out), 200);
    EQ(out[5] & 0x03, IDLE_1C3[5] & 0x03);     /* stock counter preserved */

    /* engaged, stock AEB (high pressure) beats mild op -> forward stock untouched */
    uint8_t aeb[8];
    leaf_1c3_encode(aeb, 600, true, true, 1);
    gw_init(&s, 50);
    gw_set_op(&s, 1000, true, true, 50, false, 0);
    CHECK(gw_on_adas_frame(&s, 1000, LEAF_ID_BRAKE, aeb, out) == GW_FORWARD);
    CHECK(memcmp(out, aeb, 8) == 0);           /* AEB passes through intact */

    /* engaged but command gone stale -> fail open (forward stock) */
    gw_init(&s, 50);
    gw_set_op(&s, 1000, true, true, 200, false, 0);
    CHECK(gw_on_adas_frame(&s, 1100, LEAF_ID_BRAKE, IDLE_1C3, out) == GW_FORWARD);

    /* engaged, op regen, stock 2B0 active -> substitute op command, keeping the stock
     * byte-3 state field and counter */
    uint8_t act[8];
    leaf_2b0_encode(act, 2500, true, 7); act[3] = 0x8c;
    gw_init(&s, 50);
    gw_set_op(&s, 1000, true, false, 0, true, 2700);
    CHECK(leaf_2b0_valid(act));
    CHECK(gw_on_adas_frame(&s, 1000, LEAF_ID_ACCEL, act, out) == GW_SUBSTITUTE);
    CHECK(leaf_2b0_valid(out));
    EQ(leaf_2b0_command(out), 2700);
    EQ(out[3], act[3]);
    CHECK(leaf_2b0_active(out));
    EQ(out[6] >> 4, act[6] >> 4);

    /* the same request against stock's INACTIVE frames (ICC off, or in Park): untouched, whatever
     * openpilot asks. Fourth drive: 8 s of this ended in a malfunction warning. */
    for (int k = 0; k < 2; k++) {
        const uint8_t *idle = k ? PARK_2B0 : IDLE_2B0;
        gw_init(&s, 50);
        icc_on(&s, 990);
        gw_set_op(&s, 1000, true, true, 659, true, LEAF_2B0_BRAKE);
        CHECK(gw_on_adas_frame(&s, 1000, LEAF_ID_ACCEL, idle, out) == GW_FORWARD);
        CHECK(memcmp(out, idle, 8) == 0);
        CHECK(gw_on_adas_frame(&s, 1000, LEAF_ID_BRAKE, IDLE_1C3, out) == GW_FORWARD);
        CHECK(memcmp(out, IDLE_1C3, 8) == 0);
        CHECK(!gw_handing_back(&s, 1000));
    }

    /* engaged, op accel against the same idle stock frame -> forward stock untouched */
    gw_init(&s, 50);
    gw_set_op(&s, 1000, true, false, 0, true, 2300);
    CHECK(gw_on_adas_frame(&s, 1000, LEAF_ID_ACCEL, PARK_2B0, out) == GW_FORWARD);
    CHECK(memcmp(out, PARK_2B0, 8) == 0);

    /* the first engagement on a car (2026-12-20): stock holds 32 km/h at T ~2560 and dips
     * under 2530 now and then; openpilot asks for T 2396 throughout. Every stock frame must
     * go out untouched, the dips too. (The old rule sent 2396 on the dips: a 150-count jump.) */
    gw_init(&s, 50);
    gw_set_op(&s, 1000, true, false, 0, true, 2396);
    for (int stock = 2500; stock <= 2580; stock++) {
        uint8_t in[8];
        leaf_2b0_encode(in, stock, true, (uint8_t)(stock & 0x0F));
        CHECK(gw_on_adas_frame(&s, 1000, LEAF_ID_ACCEL, in, out) == GW_FORWARD);
        CHECK(memcmp(out, in, 8) == 0);
    }

    /* engaged, stock friction-brake marker beats op accel -> forward stock untouched */
    gw_init(&s, 50);
    gw_set_op(&s, 1000, true, false, 0, true, 2300);
    CHECK(gw_on_adas_frame(&s, 1000, LEAF_ID_ACCEL, BRK_2B0, out) == GW_FORWARD);
    CHECK(memcmp(out, BRK_2B0, 8) == 0);

    /* a non-controlled frame always forwards, even engaged */
    uint8_t other[8] = {1,2,3,4,5,6,7,8};
    gw_init(&s, 50);
    gw_set_op(&s, 1000, true, true, 200, true, 2300);
    CHECK(gw_on_adas_frame(&s, 1000, 0x355, other, out) == GW_FORWARD);
    CHECK(memcmp(out, other, 8) == 0);
}

/* --- openpilot's two command frames age separately (gw_on_op_frame) --------- */

static void op_accel(gw_state *s, uint32_t t, int cmd, bool active, unsigned n) {
    uint8_t d[8];
    leaf_2b0_encode(d, cmd, active, (uint8_t)(n & 0x0F));
    gw_on_op_frame(s, t, LEAF_ID_ACCEL, d);
}

static void op_brake(gw_state *s, uint32_t t, int pressure, bool active, unsigned n) {
    uint8_t d[8];
    leaf_1c3_encode(d, pressure, active, active, (uint8_t)(n & 0x03));
    gw_on_op_frame(s, t, LEAF_ID_BRAKE, d);
}

/* Present both stock idle frames (ICC active) at `now` and check what goes out for each.
 * want_cmd / want_p < 0: that frame must leave untouched, byte for byte. */
static void stock_out(gw_state *s, uint32_t now, int want_cmd, int want_p) {
    uint8_t out[8], ACT_IDLE[8];
    leaf_2b0_encode(ACT_IDLE, LEAF_2B0_IDLE, true, 0);       /* ICC controlling, asking for nothing */
    gw_action a = gw_on_adas_frame(s, now, LEAF_ID_ACCEL, ACT_IDLE, out);
    if (want_cmd < 0) {
        EQ(a, GW_FORWARD); CHECK(memcmp(out, ACT_IDLE, 8) == 0);
    } else {
        EQ(a, GW_SUBSTITUTE); CHECK(leaf_2b0_valid(out));
        EQ(leaf_2b0_command(out), want_cmd); CHECK(leaf_2b0_active(out));
    }
    a = gw_on_adas_frame(s, now, LEAF_ID_BRAKE, IDLE_1C3, out);
    if (want_p < 0) {
        EQ(a, GW_FORWARD); CHECK(memcmp(out, IDLE_1C3, 8) == 0);
    } else {
        EQ(a, GW_SUBSTITUTE); CHECK(leaf_1c3_valid(out));
        EQ(leaf_1c3_pressure(out), want_p); CHECK(leaf_1c3_active(out));
    }
}

/* b: the time base, so the same scenarios also run across the uint32 wrap */
static void op_frame_scenarios(uint32_t b) {
    gw_state s;
    uint8_t out[8];

    /* the 0x2B0 stream stops; valid INACTIVE 0x1C3 frames keep coming (ordinary
     * traffic without friction braking, and the brake half of a disengage whose 0x2B0
     * half was lost). The old 0x2B0 request must expire with its own age. */
    gw_init(&s, 50);
    op_accel(&s, b, 2700, true, 0); op_brake(&s, b, 0, false, 0);
    stock_out(&s, b, 2700, -1);
    for (uint32_t t = 10; t <= 1000; t += 10) {
        op_brake(&s, b + t, 0, false, t / 10);
        stock_out(&s, b + t, t <= 50 ? 2700 : -1, -1);
    }

    /* the 0x1C3 stream stops; active 0x2B0 frames keep coming. Neither the old
     * friction-brake request nor the fresh 0x2B0 request may go out. */
    gw_init(&s, 50);
    op_accel(&s, b, 3415, true, 0); op_brake(&s, b, 264, true, 0);
    stock_out(&s, b, 3415, 264);
    for (uint32_t t = 10; t <= 1000; t += 10) {
        op_accel(&s, b + t, 2700, true, t / 10);
        stock_out(&s, b + t, t <= 50 ? 2700 : -1, t <= 50 ? 264 : -1);
        if (t == 10) {  /* both fresh: exact frames (0x1C3 as in the 2026-12-18 review's replay) */
            uint8_t A[8], S2[8];   /* T 2700, active, stock's counter and byte-3 state */
            leaf_2b0_encode(S2, LEAF_2B0_IDLE, true, IDLE_2B0[6] >> 4);   /* stock: ICC active, idle request */
            leaf_2b0_encode(A, 2700, true, S2[6] >> 4); A[3] = S2[3]; A[4] |= 0x40;
            static const uint8_t B[8] = {0x10,0x80,0x00,0x00,0x64,0x84,0xff,0x3b};
            gw_on_adas_frame(&s, b + t, LEAF_ID_ACCEL, S2, out); CHECK(memcmp(out, A, 8) == 0);
            gw_on_adas_frame(&s, b + t, LEAF_ID_BRAKE, IDLE_1C3, out); CHECK(memcmp(out, B, 8) == 0);
        }
    }

    /* both stop: 50 ms still passes, 51 ms does not */
    gw_init(&s, 50);
    op_accel(&s, b, 2700, true, 0); op_brake(&s, b, 0, false, 0);
    stock_out(&s, b + 50, 2700, -1);
    stock_out(&s, b + 51, -1, -1);
    stock_out(&s, b + 1000, -1, -1);

    /* from startup, only one id ever arrives: nothing is substituted */
    gw_init(&s, 50);
    for (uint32_t t = 0; t <= 200; t += 10) { op_accel(&s, b + t, 2700, true, t / 10); stock_out(&s, b + t, -1, -1); }
    gw_init(&s, 50);
    for (uint32_t t = 0; t <= 200; t += 10) { op_brake(&s, b + t, 264, true, t / 10); stock_out(&s, b + t, -1, -1); }

    /* the partner turns invalid (bad checksum) while the other continues */
    gw_init(&s, 50);
    op_accel(&s, b, 2700, true, 0); op_brake(&s, b, 264, true, 0);
    for (uint32_t t = 10; t <= 200; t += 10) {
        uint8_t bad[8];
        leaf_1c3_encode(bad, 264, true, true, (uint8_t)((t / 10) & 3));
        bad[7] ^= 0xFF;
        CHECK(!leaf_1c3_valid(bad));
        gw_on_op_frame(&s, b + t, LEAF_ID_BRAKE, bad);
        op_accel(&s, b + t, 2700, true, t / 10);
        stock_out(&s, b + t, t <= 50 ? 2700 : -1, t <= 50 ? 264 : -1);
    }

    /* the older half sets the age: 0x2B0 at b, 0x1C3 30 ms later */
    gw_init(&s, 50);
    op_accel(&s, b, 2700, true, 0); op_brake(&s, b + 30, 264, true, 0);
    stock_out(&s, b + 50, 2700, 264);
    stock_out(&s, b + 51, -1, -1);

    /* recovery after a gap needs both halves back */
    op_accel(&s, b + 2000, 2700, true, 1);
    stock_out(&s, b + 2000, -1, -1);
    op_brake(&s, b + 2001, 264, true, 1);
    stock_out(&s, b + 2001, 2700, 264);

    /* a complete disengage takes effect at once */
    op_accel(&s, b + 2010, LEAF_2B0_IDLE, false, 2); op_brake(&s, b + 2010, 0, false, 2);
    stock_out(&s, b + 2010, -1, -1);

    /* other ids on openpilot's bus change nothing */
    gw_init(&s, 50);
    op_accel(&s, b, 2700, true, 0); op_brake(&s, b, 0, false, 0);
    gw_on_op_frame(&s, b + 40, 0x5FFu, IDLE_2B0);
    stock_out(&s, b + 51, -1, -1);
}

static void test_op_frames(void) {
    op_frame_scenarios(1000);
    op_frame_scenarios(0xFFFFFF00u);   /* the scenarios cross the uint32 wrap */
}

/* one stock 0x2B0 frame in, the request that goes to the car out */
static int wire(gw_state *s, uint32_t now, int stock_cmd, bool stock_active) {
    uint8_t in[8], out[8];
    leaf_2b0_encode(in, stock_cmd, stock_active, (uint8_t)(now / 10));
    gw_action a = gw_on_adas_frame(s, now, LEAF_ID_ACCEL, in, out);
    if (a == GW_FORWARD) CHECK(memcmp(in, out, 8) == 0);
    else { CHECK(leaf_2b0_valid(out)); CHECK(memcmp(in, out, 8) != 0); EQ(out[6] >> 4, in[6] >> 4); }
    return leaf_2b0_command(out);
}

/* The third engagement's end state: openpilot holding T 2777, stock wound up to 2057. */
static void handback_scenarios(uint32_t b, bool silent) {
    gw_state s; gw_init(&s, 50);
    uint32_t t = b;
    for (int i = 0; i < 20; i++, t += 10) {
        op_accel(&s, t, 2777, true, i); op_brake(&s, t, 0, false, i);
        EQ(wire(&s, t, 2057, true), 2777);
    }
    CHECK(gw_handing_back(&s, t));
    /* openpilot lets go: by going silent, or by sending inactive frames */
    int prev = 2777, n = 0;
    if (silent) {                                /* its last command still counts for timeout_ms: 190 ms stale at most */
        for (int i = 0; i < 4; i++, t += 10) EQ(wire(&s, t, 2057, true), 2777);
        t += 10;                                 /* last frame at b+190, now b+250: stale */
    }
    for (; n < 2000; n++, t += 10) {
        if (!silent) { op_accel(&s, t, LEAF_2B0_IDLE, false, n); op_brake(&s, t, 0, false, n); }
        int w = wire(&s, t, 2057, true);
        if (w == 2057) break;
        if (n == 0) prev = LEAF_2B0_IDLE;        /* the slowing goes at once; only acceleration is stepped in */
        EQ(w, prev - GW_HANDBACK_STEP);          /* one step per frame, never a jump */
        CHECK(gw_handing_back(&s, t));           /* the request copy stays ours meanwhile */
        prev = w;
    }
    EQ(n, (LEAF_2B0_IDLE - 2057) / GW_HANDBACK_STEP - 1);
    EQ(prev, 2057 + GW_HANDBACK_STEP);
    CHECK(!gw_handing_back(&s, t));
    EQ(wire(&s, t + 10, 2057, true), 2057);      /* and it is over: stock's frames pass untouched */
    EQ(wire(&s, t + 20, 2100, true), 2100);
    EQ(wire(&s, t + 30, 2000, true), 2000);      /* no ramp left behind to catch a later stock move */

    /* during a hand-back, stock asking for more slowing than the ramp passes at once, and ends it */
    gw_init(&s, 50); t = b;
    op_accel(&s, t, 2700, true, 0); op_brake(&s, t, 0, false, 0);
    EQ(wire(&s, t, 2100, true), 2700);
    t += 60;                                      /* openpilot stale */
    EQ(wire(&s, t, 2100, true), 2100);            /* 60 ms without a 0x2B0 either: the hold is stale too, no ramp */
    gw_init(&s, 50); t = b;
    op_accel(&s, t, 2700, true, 0); op_brake(&s, t, 0, false, 0);
    EQ(wire(&s, t, 2100, true), 2700);
    for (int i = 1; i <= 8; i++) EQ(wire(&s, t + 10 * i, 2100, true), i <= 5 ? 2700 : LEAF_2B0_IDLE - (i - 5) * GW_HANDBACK_STEP);
    EQ(wire(&s, t + 90, 2900, true), 2900);       /* stock brakes harder: untouched */
    EQ(wire(&s, t + 100, 2100, true), 2100);      /* the hand-back ended there */

    /* the brake marker and an ICC that switched off are never held back */
    for (int k = 0; k < 2; k++) {
        gw_init(&s, 50); t = b;
        op_accel(&s, t, 2700, true, 0); op_brake(&s, t, 0, false, 0);
        EQ(wire(&s, t, 2100, true), 2700);
        t += 60;
        op_accel(&s, t - 55, 2700, true, 1);      /* keep the hold fresh but openpilot stale: only one half */
        EQ(wire(&s, t - 50, 2100, true), 2700);
        if (k == 0) EQ(wire(&s, t, LEAF_2B0_BRAKE, true), LEAF_2B0_BRAKE);
        else        EQ(wire(&s, t, LEAF_2B0_IDLE, false), LEAF_2B0_IDLE);
        CHECK(!gw_handing_back(&s, t));
    }

    /* fourth drive: holding the car stopped on the brake marker, driver presses the accelerator, openpilot
     * goes inactive, stock sits at an active idle request: nothing is held back */
    gw_init(&s, 50); t = b;
    for (int i = 0; i < 5; i++, t += 10) {
        op_accel(&s, t, LEAF_2B0_BRAKE, true, i); op_brake(&s, t, 659, true, i);
        EQ(wire(&s, t, 2475, true), LEAF_2B0_BRAKE);
    }
    op_accel(&s, t, LEAF_2B0_IDLE, false, 5); op_brake(&s, t, 0, false, 5);
    EQ(wire(&s, t, LEAF_2B0_IDLE, true), LEAF_2B0_IDLE);
    CHECK(!gw_handing_back(&s, t));
    /* ... and with stock wanting acceleration, the marker is not where the steps start */
    gw_init(&s, 50); t = b;
    op_accel(&s, t, LEAF_2B0_BRAKE, true, 0); op_brake(&s, t, 659, true, 0);
    EQ(wire(&s, t, 2400, true), LEAF_2B0_BRAKE);
    op_accel(&s, t + 10, LEAF_2B0_IDLE, false, 1); op_brake(&s, t + 10, 0, false, 1);
    EQ(wire(&s, t + 10, 2400, true), LEAF_2B0_IDLE - GW_HANDBACK_STEP);
    EQ(wire(&s, t + 20, 2400, true), LEAF_2B0_IDLE - 2 * GW_HANDBACK_STEP);

    /* openpilot's own move toward acceleration is not slowed while it is active */
    gw_init(&s, 50); t = b;
    op_accel(&s, t, 2777, true, 0); op_brake(&s, t, 0, false, 0);
    EQ(wire(&s, t, 2057, true), 2777);
    op_accel(&s, t + 10, 2400, true, 1); op_brake(&s, t + 10, 0, false, 1);
    EQ(wire(&s, t + 10, 2057, true), 2400);
}

static void test_handback(void) {
    handback_scenarios(1000, true);  handback_scenarios(1000, false);
    handback_scenarios(0xFFFFFF00u, true);  handback_scenarios(0xFFFFFF00u, false);   /* across the wrap */
}

/* 0x2B0 -> 0x2F9 pairs from stock logs (the car's own relay) */
static void test_mirror(void) {
    static const struct { uint8_t req[8]; uint8_t copy[2]; } V[] = {
        {{0x3f,0x60,0x9c,0xac,0x5b,0x00,0x5e,0x06}, {0x63,0xf5}},
        {{0x01,0x6e,0x9f,0xac,0x5b,0x00,0x7e,0x0c}, {0x60,0x17}},
    };
    uint8_t out[2];
    for (unsigned i = 0; i < sizeof(V) / sizeof(V[0]); i++) {
        CHECK(leaf_2b0_valid(V[i].req));
        leaf_2f9_from_2b0(V[i].req, out);
        CHECK(memcmp(out, V[i].copy, 2) == 0);
        EQ((out[0] << 4) | (out[1] >> 4), 4095 - leaf_2b0_command(V[i].req));
    }
    leaf_2f9_from_2b0(IDLE_2B0, out);              /* idle request: 1500, as the car sends with ICC off */
    EQ((out[0] << 4) | (out[1] >> 4), 1500);

    gw_state s; gw_init(&s, 50);
    /* openpilot present: both halves, fresh, engaged or not */
    CHECK(!gw_op_present(&s, 0));
    op_accel(&s, 1000, LEAF_2B0_IDLE, false, 0);
    CHECK(!gw_op_present(&s, 1000));               /* one half is not a comma that controls */
    op_brake(&s, 1000, 0, false, 0);
    CHECK(gw_op_present(&s, 1000)); CHECK(gw_op_present(&s, 1050)); CHECK(!gw_op_present(&s, 1051));

    /* off: nothing. on: every other valid 0x2B0, built from the STOCK frame */
    CHECK(!gw_mirror_frame(&s, LEAF_ID_ACCEL, A_2B0, out));
    gw_set_mirror(&s, true);
    int sent = 0;
    for (int i = 0; i < 100; i++) {
        uint8_t in[8], want[2];
        leaf_2b0_encode(in, 2300 + i, true, (uint8_t)i);
        leaf_2f9_from_2b0(in, want);
        CHECK(!gw_mirror_frame(&s, LEAF_ID_BRAKE, IDLE_1C3, out));    /* other ids never, and don't shift the cadence */
        bool tx = gw_mirror_frame(&s, LEAF_ID_ACCEL, in, out);
        EQ(tx, i % 2 == 0);
        if (tx) { sent++; CHECK(memcmp(out, want, 2) == 0); EQ(out[1] & 0x0F, i & 0x0F); }
    }
    EQ(sent, 50);
    uint8_t bad[8]; memcpy(bad, A_2B0, 8); bad[0] ^= 0x01;           /* inverse copy broken */
    CHECK(!leaf_2b0_valid(bad));
    CHECK(!gw_mirror_frame(&s, LEAF_ID_ACCEL, bad, out));
    CHECK(gw_mirror_frame(&s, LEAF_ID_ACCEL, A_2B0, out));           /* the bad frame did not use the slot */
    gw_set_mirror(&s, false);
    CHECK(!gw_mirror_frame(&s, LEAF_ID_ACCEL, A_2B0, out));
    gw_set_mirror(&s, true);
    CHECK(gw_mirror_frame(&s, LEAF_ID_ACCEL, A_2B0, out));           /* a new run starts with a frame */

    /* the copy is the stock request even while the car gets openpilot's */
    gw_set_op(&s, 2000, true, false, 0, true, 2700);
    uint8_t in[8], car[8];
    leaf_2b0_encode(in, 2400, true, 3);
    EQ(gw_on_adas_frame(&s, 2000, LEAF_ID_ACCEL, in, car), GW_SUBSTITUTE);
    EQ(leaf_2b0_command(car), 2700);
    gw_set_mirror(&s, false); gw_set_mirror(&s, true);
    CHECK(gw_mirror_frame(&s, LEAF_ID_ACCEL, in, out));
    EQ((out[0] << 4) | (out[1] >> 4), 4095 - 2400);
}

int main(void) {
    test_1c3();
    test_2b0();
    test_heartbeat();
    test_mode();
    test_arbitration();
    test_engine();
    test_op_frames();
    test_mirror();
    test_handback();
    if (fails) { printf("\n%d test(s) FAILED\n", fails); return 1; }
    printf("all tests passed\n");
    return 0;
}
