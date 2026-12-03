# ZE1 service manual: what it says about our buses

Facts read from the 2018+ Leaf (ZE1) electronic service manual, *Electrical &
Power Controls* (LAN / CAN diagnosis) and *Cruise Control & Driver Assistance*
(ADAS control unit). Read 2026-12-03. The manual itself is Nissan's and is not
in this repo; only these facts are. Connector and terminal numbers are the
manual's.

## The ADAS control unit connector (M2)

| M2 terminal | what | manual's check |
|---|---|---|
| 1 / 2 | **ADAS CAN**, ADAS control unit ↔ 6CH CAN gateway (what comma's harness calls V-CAN, panda bus 0/2) | 54–66 Ω across 1–2 with the ADAS unit unplugged: two terminators, both in the 6CH CAN gateway |
| 5 | ground | continuity to ground |
| 6 / 7 | **ITS CAN 1**: ADAS control unit ↔ distance sensor (front radar, E47 terminals 3 / 2) ↔ CAN terminator E58 (terminals 3 / 2) | 108–132 Ω across 6–7 with the ADAS unit unplugged (E58); the ADAS unit has its own terminator too |
| 8 / 9 | **Chassis CAN 2**: ADAS control unit ↔ chassis control module (B64 terminals 11 / 8) | 108–132 Ω inside each unit, across ADAS 8–9 and CCM 11–8 |
| 12 | power: 0 V with the power switch off, battery voltage with it on | the IGN we power from |

This matches `HARDWARE.md`'s table (from comma's drawings and the harness
pinout): V-CAN on 1/2, Chassis CAN on 8/9, ITS-CAN on 6/7, GND 5, IGN 12.

## Chassis CAN 2 is a two-node bus

The segment comma's harness splits, and leaf-gw sits in, has exactly two
nodes: the **ADAS control unit** and the **chassis control module (CCM)**.
Each has its own internal ~120 Ω terminator.

The brakes are not on it. The manual's Chassis CAN 1 holds the CCM, the ABS
actuator and electric unit, the electrically-driven intelligent brake unit,
the electric parking brake module, the EPS control unit, the steering angle
sensor and the tire-pressure unit. So the CCM sits between the two: ADAS
sends 0x2B0 / 0x1C3 on Chassis CAN 2, and the CCM acts on them on Chassis
CAN 1.

What follows for leaf-gw:

- **Termination (rev A is right).** Joined (relay de-energized, fail-open),
  the bus is ADAS 120 Ω ∥ CCM 120 Ω ≈ 60 Ω, so the gateway must add none; with
  the bus split, each half keeps only its own end's 120 Ω and needs one more
  at the gateway. That is exactly K1 (ADAS side) and K2 (car side) switching
  our terminators in only when energized (`hardware/board/SPEC.md`).
- **Bench check:** with the car off and the gateway out, 8–9 at the harness
  should read about 60 Ω; each half on its own about 120 Ω.
- **Naming.** "Chassis side" is the CCM, not the ABS directly. The diagrams
  (`docs/architecture.mmd`, `docs/sequence.mmd` and their README copies) now
  show Chassis CAN 2 ending at the CCM, with the ABS / brake unit and the EPS
  on Chassis CAN 1 behind it (the VCM is elsewhere, on Vehicle / EV CAN).
- **What we're impersonating to.** Our substituted 0x2B0 / 0x1C3 are judged by
  the CCM, which may check them (counters, plausibility) before the brakes see
  anything. The phase-0 validator's job (`tools/leaf_iccan_check.py`) is
  unchanged; just know the receiver is the CCM.

## Which pin is CAN-H: 8 (and 1)

- **comma's drawing** ([`harness/v3/Nissan_A_Harness.pdf`](https://github.com/commaai/hardware/blob/master/harness/v3/Nissan_A_Harness.pdf),
  dated 7 Mar 2025, read at commaai/hardware fd24089): on the ADAS-side TE
  1717112-2, "looking at the back of the connector", CAN2_H orange → 1,
  CAN2_L green → 2, GND black → 5, CAN1_H pink → **8**, CAN1_L blue → **9**,
  IGN brown → 12; 6 and 7 are pass-throughs. This is what `HARDWARE.md` uses.
- **The ESM excerpts we have don't say.** They give the pairings (CCM B64
  11 ↔ ADAS M2 8, CCM 8 ↔ ADAS 9; ADAS 6 ↔ radar E47 3, 7 ↔ 2) but not which
  wire is H. The ADAS and CCM terminal tables and the wiring diagrams that
  would say are not in the volumes we have (they only point to "Wiring
  Diagram"); the two tables that do name CAN-H / CAN-L are the electric
  parking brake module's and the BCM's.
- **Confirm on the car** before relying on it: with the car on and the bus
  awake, against ground CAN-H idles near 2.5 V and rises to about 3.5 V when
  dominant, CAN-L falls to about 1.5 V (a meter shows CAN-H slightly above
  2.5 V, CAN-L slightly below). A swap does no damage (the transceivers just
  see no valid frames), and the Ocelot capture would show it at once.
- ITS CAN 1 (6 / 7): H / L not known from either source.

## ITS CAN 1 carries the front radar

The distance sensor (radar) talks only to the ADAS control unit, on ITS CAN 1
(M2 6/7), with a terminator E58 in the harness at the far end. A listen-only
tap on 6/7 sees the radar's output. See `docs/idea-usb-radar.md`.

Other buses the manual lists, for reference: Vehicle CAN (VCM, IPDM E/R,
airbag, meter, TPMS, VSP, BCM), EV CAN (VCM, inverter, PDM, A/C, Li-ion battery
controller), ITS CAN 2 (around-view monitor, side radars), and the 6CH CAN
gateway joining several of them.
