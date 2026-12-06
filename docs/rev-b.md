# Rev B: ideas

Not designed yet. Rev A (`hardware/board/`) is being built; this file collects
what rev B could add and why, so the decisions are written down before the
schematic starts. Inputs: Discord (Sathans, 2026-12-03 and -04), the ZE1
service manual (`docs/esm-findings.md`), our car's logs.

## Two MCUs, two jobs

Rev B splits the board along the line between what can affect the brakes and
what can't, with the same MCU on both sides:

| | MCU | power | CAN | job |
|---|---|---|---|---|
| **gateway** | STM32F413 (as rev A, Ocelot-compatible) | IGN | Chassis CAN 2 ADAS side, car side, (third controller spare or V-CAN) | arbitration, fail-open relay, watchdog; unchanged in spirit |
| **features** | a second STM32F413 | comma power's constant 12 V | OBD CAN, ITS CAN 1 (listen-only), one spare | battery polling, radar capture |

Why two: the battery and radar work is convenience, and the gateway is on the
brake path. Keeping it on a separate chip means a bug or crash there can't
change what the gateway does with brake frames, and leaves the gateway's
firmware as small as rev A's.

Why the same MCU (decided 2026-12-05): the features chip's job is to get data
to the comma, which already has the radio, storage, uploads and screen; a
phone link or remote status belongs there, not on the board. One MCU means
one toolchain, one debug probe, one firmware tree (the panda / Ocelot tree),
and no radio on the car's buses. An ESP32-C6 (two CAN controllers, BLE /
Wi-Fi, ESCargot Express) was considered and dropped for that reason: a
radio-reachable chip that can transmit on the OBD bus could send diagnostic
writes or resets to any ECU behind the 6CH gateway.

## What the features MCU does

1. **Battery, like Leaf Spy.** Polls the Li-ion battery controller
   (0x79B → 0x7BB, KWP `21 NN` read groups) about once a second while the car
   is on, and while charging. Read requests and ISO-TP flow control only; no
   writes, resets or routines in the code at all. Waits about 15 s after
   ignition so it doesn't overlap the comma's own fingerprint queries on the
   same bus.
2. **Radar.** Listens on ITS CAN 1 and keeps the radar's target frames. The
   CAN controller runs in silent mode, and the transceiver is listen-only in
   hardware too: its **TXD is not connected to the MCU** but tied to VIO, so
   the transmitter stays recessive and can't send a frame or an ACK, whatever
   the firmware does. (The TJA1042 has no silent mode to use instead: per its
   datasheet, Rev. 12, §7.1 it has only Normal and Standby, and in Standby it
   "is not able to transmit or correctly receive data"; pin 8 is STB. TXD has
   an internal pull-up to VIO, §7.2.3; tie it firmly anyway.) The bus is
   already terminated at both ends, so the tap adds no terminator. This
   replaces "transceiver 3 on ITS" in `docs/idea-usb-radar.md`; the gateway
   needs no ITS transceiver or radar code.
3. **Sleep.** On constant 12 V it must sleep between charging checks; an F413
   in stop mode is a few µA.

## Getting the data to the comma

Through the gateway, which already transmits on Chassis CAN 2's car side
(panda bus 1), so the brake-side bus keeps a single transmitter from the
board:

- The features MCU sends a compact summary (SOC, SOH, Hx, pack voltage and
  current, min / max cell voltage, temperatures; radar tracks) to the
  gateway over a UART.
- The gateway checks it and sends it on **fixed private IDs only**, numbered
  above (so lower priority than) 0x2B0 / 0x1C3 and the command IDs, with a
  rate cap. The features MCU has no way to make it send anything else.
- The messages are ordinary DBC-defined CAN frames, so the openpilot fork
  parses them like any car message, logs them, and they upload with every
  drive; Cabana / `candump` read them too.
- The comma never touches its OBD mux after startup, so bus 1 stays free for
  option A's commands (`docs/idea-usb-radar.md`).

The UART crosses two power domains (constant 12 V and IGN): it needs buffers
that are high-impedance when either side is unpowered, so neither MCU
back-powers the other. Same lesson as the ESCargot IO board's stacked design.

## Connectors

- **comma power pass-through.** comma power reaches the harness box on a
  4-pin Molex carrying power and OBD CAN (comma's harness README and box
  block diagram). Rev B takes comma power in and passes it on to the box
  over a short lead, tapping the OBD CAN pair (no termination added) and the
  constant 12 V. The part number of the 4-pin isn't known yet: read it off
  the box.
- **ITS CAN 1.** ADAS M2 6 / 7 aren't on the 18-pin box. Either our own
  car-harness cable carrying them on 18-pin 10 / 12 (unwired on the Nissan A
  harness), or a Y-adapter at the ADAS connector (see
  `docs/idea-usb-radar.md`).

## Unchanged from rev A

The requirements in `hardware/board/SPEC.md` still hold for the gateway:
unpowered, reset or crashed means stock; fail-open relay; firmware compatible
with the Ocelot. The gateway stays on IGN: constant 12 V powers only the
features MCU. Nothing on the features side is in the brake path.

## Open points

- The 4-pin Molex part number (comma power ↔ harness box).
- Leaf Spy's battery groups and their decoding: check against a real Leaf
  Spy session or another source before trusting any number.
- The radar's target messages: still no DBC; the capture spike in
  `docs/idea-usb-radar.md` comes first.
- Sleep current on constant 12 V while parked, measured.
- The comma side: an openpilot fork that parses the private IDs and logs them
  (a `custom.capnp` message, logged fully into qlogs).
