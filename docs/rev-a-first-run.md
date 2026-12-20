# Rev A, board 0012: first power and first runs on a car

2026-12-20. One board, one car (2018 Leaf SL, ZE1, comma's Nissan A harness).
Firmware `leaf_gw_board` built from `1929952`. The comma ran its usual
software (a sunnypilot build without the leaf-gw patches), so the gateway only
forwarded: it never substituted a request.

**Not the checklist's order.** [`BRINGUP.md`](../backends/panda/BRINGUP.md)
says bench first, all steps. Here steps 1 to 3 were done on the bench and the
board then went straight into the owner's test car, parked first. Steps 4 to 7
(heartbeat and engage with CAN adapters, the coil self-test on a scope, the
forced faults, the watchdog) have not been run on any board. The checklist's
order still stands for the other boards and before anything beyond forwarding.

## Bench

| step | check | result |
|---|---|---|
| 1 | J1-9 ↔ J1-8 and J1-11 ↔ J1-7 through the relays' NC contacts | continuous |
| 1 | J2-9 and J2-11 | connect to nothing (not to their neighbours, not to J1-9 / J1-11) |
| 1 | GND against every J1 and J2 pin | only the GND pins |
| 1 | `5V IGN`, `5V SYS`, `VIN` pads against GND | no short |
| 1 | pass-throughs J1-n ↔ J2-n (4, 6, 16, 18 checked) | continuous |
| 3 | ROM DFU over USB-C, DFU button held | enumerates as `0483:df11`; both images written |
| 2 | 12 V on J1 pin 2, GND on pin 1 | 24 mA; PWR on; STAT 1 Hz; relays silent |
| 2 | +5V_IGN / +5V_SYS / +3V3 | 5.28 V / 4.99 V / 3.29 V |

DFU enumerating also shows the 8 MHz crystal starts (the ROM needs it for
USB). Two of the first three USB cables tried carried no data.

## On the car, parked

Board between the car-harness cable (J1) and the harness box (J2, through a
stock cable with all 18 positions wired; see `hardware/board/ORDER.md`).

- No LEDs until the car is on. Then PWR on and STAT solid within about a
  second, with no slow-blink phase to see: `ENGAGED`.
- No warnings on the dash, at start or after.
- Read from the comma's `can` stream: heartbeat `0x5FF` on bus 2 at 50 Hz with
  status `01` (`INLINE`) in every frame; on bus 1 (Chassis CAN 2 as the car
  receives it, so after the gateway) `0x2B0` and `0x1C3` at 99.9 Hz with no
  step missing in their rolling counters over 30 s (2,997 frames each), and
  `0x288`, `0x28E`, `0x28F` at 50 Hz.
- Car off and on again: `ENGAGED` again, same readings.
- The panda forwards `0x5FF` to the car side of V-CAN as well. Nothing reacted
  to it.

## Driving

A recorder on the comma wrote one line a second: frame counts and counter
steps for `0x2B0` / `0x1C3` on bus 1, the heartbeat status, and what the
requests carried.

| | drive 1 | drive 2 |
|---|---:|---:|
| seconds recorded / moving | 322 / 224 | 494 / 359 |
| top speed, km/h | 49 | 57 |
| `0x2B0` and `0x1C3` frames, each | 32,347 | 49,616 |
| rolling-counter steps missed | 0 | 0 |
| seconds with under 90 frames of either | 0 | 0 |
| heartbeat `INLINE` | every second | every second |
| seconds with ICC active | 0 | 154 |
| seconds with a friction request | 0 | 16 |

Drive 1 was without ProPILOT's cruise, so every request was the stock idle
frame. Drive 2 used it, following traffic:

- the 16 friction-request seconds were all with the driver's foot off the
  brake, peak pressure 719, including a 3 s hold at a standstill behind a car;
- in all 16, `0x1C3` byte 5 bit 2 was set and the stop lamp status
  (`0x35D` byte 4 bit 4) was on, as in the fleet logs
  ([`adas-silence-notes.md`](adas-silence-notes.md));
- the driver saw no warning and nothing odd.

Strongest stock acceleration request by speed in drive 2 (lower T is more
acceleration; openpilot's limit is T 2272):

| speed, km/h | seconds active | lowest T |
|---|---:|---:|
| 1–10 | 14 | 2350 |
| 11–22 | 20 | 2138 |
| 23–40 | 46 | 2211 |
| 41+ | 71 | 2291 |

## What this shows, and what it doesn't

Shown, on this board and this car: the supply path and rails, the relays
engaging and releasing with the ignition, the coil self-test and bypass probe
passing, all three transceivers, and forwarding that keeps every `0x2B0` and
`0x1C3` frame in order at 100 Hz, including real ICC acceleration, braking
and hold requests.

Not shown: substitution (the gateway replacing a request with openpilot's);
any fault path; the TPS3828 dropping the relays when the MCU stops; the
0.4 ms coil pulses leaving the contacts still; termination measured on the
split bus; anything on the other boards.
