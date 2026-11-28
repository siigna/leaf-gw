/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Stephen Bouche. See LICENSE and ATTRIBUTION.md. */
/* gw_supervisor.h -- bring-up / fail-open relay supervisor for the gateway.
 *
 * Pure C, host-tested (test_gw_supervisor.c). It owns the order the board
 * SPEC ("Fail-open relay", "Firmware order") requires:
 *   bring up the transceivers -> coil-sense self-test -> energize the relays
 *   -> coil sense low -> bypass-opened probe -> start forwarding;
 *   on any fault: stop forwarding -> release the relays.
 * and the external watchdog (TPS3828) kick, which it only toggles from
 * sup_step(), i.e. from the main loop, and only while every health input is
 * good. A stalled main loop never calls sup_step (no kick -> the watchdog pulls
 * NRST, which also drops the relay through the AND gate); a stalled forwarding
 * path stops the RX counters and trips SUP_F_STALL here.
 *
 * Faults latch until power-cycle (IGN off/on): one fault puts the car on the
 * stock path for the rest of the drive instead of retrying on a flaky bus.
 *
 * The backend implements the sup_hw_* seam; the test records the calls.
 */
#ifndef GW_SUPERVISOR_H
#define GW_SUPERVISOR_H

#include <stdint.h>
#include <stdbool.h>

#define SUP_XCVR_SETTLE_MS   10u   /* TJA1042 standby -> normal is ~50 us; margin  */
#define SUP_RELAY_SETTLE_MS  10u   /* G6K-2F-Y operate time <= 3 ms; margin        */
#define SUP_RX_STALE_MS     250u   /* a side silent this long = stalled or dead    */
#define SUP_KICK_MS         100u   /* WDI edge period; TPS3828-33 timeout >= 0.9 s  */
#define SUP_IGN_MIN_MV     8000u   /* VIN_PROT below this = ignition off / USB only */
#define SUP_IGN_DEBOUNCE_MS  20u   /* ignition lost / back only after this long continuously:
                                      one noisy sample mustn't drop a bridge that can't release */

/* Coil sense (board SPEC "Coil sense"): PB0 counts, 12 bit, 3.3 V ref. */
#define SUP_COIL_HIGH_RAW  1241u   /* above: > 1.0 V at the pin, coil low side high = released */
#define SUP_COIL_LOW_RAW    372u   /* below: < 0.3 V, coil low side pulled down = energized    */
#define SUP_COIL_SETTLE_US  400u   /* self-test step settle: >= 5 x the 69 us RC            */
#define SUP_COIL_PULSE_MAX_US 500u /* self-test single-FET pulse cap, well under G6K operate */
#define SUP_COIL_ON_MS        2u   /* both on -> must read low after this (>= 1 ms real)    */

/* Bypass-opened probe: with the relays energized and nothing forwarded, the two
 * Chassis CAN halves must not share any frame id. See sup_probe_t. */
#define SUP_PROBE_FRAMES      4u   /* frames per side that must arrive with no id shared */
#define SUP_PROBE_MAX_MS     50u   /* not proven open by then = fault (bus split, unbridged) */

typedef enum {
    SUP_WAIT = 0,      /* transceivers up, relay off (stock), waiting for health */
    SUP_ENGAGING = 1,  /* relay energized, settling; not forwarding yet          */
    SUP_ENGAGED = 2,   /* relay energized and forwarding                         */
    SUP_FAULT = 3,     /* latched: not forwarding, relay off, watchdog disarmed  */
    SUP_PROBING = 4,   /* bypass-opened probe armed, not forwarding; relays on,
                          or off under the stuck policy (fault has SUP_F_STUCK)  */
    SUP_PASSTHRU = 5   /* SUP_STUCK_POLICY: relays stuck energized, bypass open:
                          forward every frame unmodified, no heartbeat           */
} sup_state_t;

/* fault reasons (sup_t.fault); latched in SUP_FAULT */
#define SUP_F_IGN    0x001u  /* ignition sense low                              */
#define SUP_F_BUSOFF 0x002u  /* a CAN controller went bus-off                   */
#define SUP_F_STALL  0x004u  /* ADAS- or car-side RX stopped (ISR or bus dead)  */
#define SUP_F_FWD    0x008u  /* a forwarding TX queue overflowed (frames lost)  */
#define SUP_F_COIL   0x010u  /* coil sense between the thresholds              */
#define SUP_F_Q1     0x020u  /* self-test: Q2-only pulse read low, Q1 shorted   */
#define SUP_F_Q2     0x040u  /* self-test: Q1-only pulse read low, Q2 shorted   */
#define SUP_F_DROP   0x080u  /* coil sense high with the coils on: relays released */
#define SUP_F_BYPASS 0x100u  /* probe saw one side's frame id on the other side,
                                or didn't prove the bypass open in time        */
#define SUP_F_STUCK  0x200u  /* coil sense low with both switches off: both FETs
                                shorted (relays held) or no coil supply        */

/* The one policy for "both off reads low" (SUP_F_STUCK at the self-test). The
 * coil sense can't tell held relays from a missing coil supply, so probe the
 * bypass with the switches off:
 *   bypass open (relays held, the bus split) -> SUP_PASSTHRU: forward both ways
 *       unmodified, so the car keeps a stock-equivalent bus; never substitute;
 *   bypass closed (relays released)          -> SUP_FAULT: stay out.
 * 0 = never pass through: every SUP_F_STUCK latches SUP_FAULT without a probe. */
#ifndef SUP_STUCK_POLICY_PASSTHRU
#define SUP_STUCK_POLICY_PASSTHRU 1
#endif

typedef struct {
    bool     ign;          /* ignition sense above SUP_IGN_MIN_MV               */
    bool     bus_off;      /* any controller bus-off since the last step        */
    uint32_t adas_rx;      /* frames received on CAN1 (ADAS side), free-running */
    uint32_t car_rx;       /* frames received on CAN2 (car side), free-running  */
    uint32_t fwd_errs;     /* TX queue overflow count, free-running             */
    uint32_t coil_raw;     /* PB0 count (ignored without coil sense)            */
    bool     shared;       /* armed probe saw an id on both sides (sup_probe_t) */
} sup_in;

typedef struct {
    sup_state_t st;
    uint16_t fault;
    bool     coil;         /* board has the two coil FETs + coil sense    */
    bool     probe_on;     /* sup_hw_probe armed                          */
    uint32_t probe_adas;   /* RX counters when the probe was armed        */
    uint32_t probe_car;
    uint32_t t_state;      /* when st was entered                     */
    uint32_t adas_rx;      /* last seen counter values ...            */
    uint32_t car_rx;
    uint32_t fwd_errs;
    uint32_t t_adas;       /* ... and when they last changed          */
    uint32_t t_car;
    bool     adas_seen;
    bool     car_seen;
    bool     kick_armed;   /* WDI driven                              */
    bool     kick_level;
    uint32_t t_kick;       /* last WDI edge                           */
    uint32_t t_ign_good;   /* last pass ignition read above / below   */
    uint32_t t_ign_low;    /* SUP_IGN_MIN_MV (debounce)               */
} sup_t;

/* hardware seam, called only from sup_init / sup_step */
void sup_hw_xcvr(bool on);       /* all three transceivers out of standby     */
/* on: forward both Chassis CAN sides; substitute: let the engine replace
 * openpilot's frames (off = copy every frame unmodified). off flushes queued
 * chassis TX frames. */
void sup_hw_forward(bool on, bool substitute);
void sup_hw_relay(bool on);      /* both coil switches: on PC8 then PB12, off PB12 then PC8 */
/* Self-test step, with interrupts off: set PB12 (Q1) and PC8 (Q2), wait
 * SUP_COIL_SETTLE_US, read the coil sense, set both low again; the pulse stays
 * under SUP_COIL_PULSE_MAX_US. Returns the PB0 count. Only with coil sense. */
uint32_t sup_hw_coil_pulse(bool q1, bool q2);
void sup_hw_probe(bool on);      /* on: clear and arm the RX id probe; off: disarm */
void sup_hw_kick(bool level);    /* drive WDI (arms the external watchdog)    */
void sup_hw_kick_release(void);  /* float WDI (disarms it)                    */
void sup_hw_led(bool on);

/* coil_sense: the leaf-gw board (Q1 + Q2 + PB0); false on the Ocelot (one relay
 * output, no sense), which skips the coil checks but still runs the probe. */
void sup_init(sup_t *s, uint32_t now_ms, bool coil_sense);
void sup_step(sup_t *s, uint32_t now_ms, const sup_in *in);

/* Heartbeat on V-CAN: sent only while no fault is recorded (also none in
 * SUP_PASSTHRU: openpilot only checks the heartbeat is there, so silence is the
 * fault report), so openpilot's rx check drops controls within ~1 s of a fault.
 * INLINE bit only while substituting is possible (SUP_ENGAGED). */
bool sup_heartbeat(const sup_t *s);
bool sup_inline(const sup_t *s);

/* PA1 ADC count (12 bit, 3.3 V ref) -> VIN_PROT in mV, through the
 * schematic's 100k / 22k divider (power.py). */
uint32_t sup_ign_mv(uint32_t adc_raw);

/* Bypass-opened probe, filled from the two Chassis CAN RX interrupts (same
 * priority, so they never preempt each other) while armed and not forwarding.
 * On one CAN bus every id has one transmitter, and stock the two halves are one
 * bus, so split they carry disjoint ids. Joined (bypass closed), every frame
 * reaches both controllers: the first id seen on both sides proves it. Ids fold
 * to 11 bits; a fold collision reads as joined, i.e. fails toward stock.
 * Never transmits. */
typedef struct {
    uint32_t seen[2][64];  /* side 0 ADAS, 1 car: one bit per 11-bit id */
    bool shared;
} sup_probe_t;
void sup_probe_clear(sup_probe_t *p);
void sup_probe_rx(sup_probe_t *p, uint32_t side, uint32_t id);

#endif
