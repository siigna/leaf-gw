# Rev B: ideas

Not designed yet. Rev A (`hardware/board/`) is being built; this file collects
what rev B could add and why, so the decisions are written down before the
schematic starts. Inputs: Discord (Sathans, 2026-12-03 and -04), the ZE1
service manual (`docs/esm-findings.md`), our car's logs.

## Two MCUs, two jobs

Rev B splits the board along the line between what can affect the brakes and
what can't:

| | MCU | power | CAN | job |
|---|---|---|---|---|
| **gateway** | STM32F413 (as rev A, Ocelot-compatible) | IGN | Chassis CAN 2 ADAS side, car side, (third controller spare or V-CAN) | arbitration, fail-open relay, watchdog; unchanged in spirit |
| **features** | ESP32-C6 | comma power's constant 12 V | OBD CAN, ITS CAN 1 (listen-only) | battery polling, radar capture, phone link |

Why two: the battery and radar work is convenience, and the gateway is on the
brake path. Keeping the convenience code on a separate chip means a bug, a
crash or a compromise there can't change what the gateway does with brake
frames. It also leaves the F413's firmware as small as rev A's.

The ESP32-C6 has two TWAI (CAN) controllers (`SOC_TWAI_CONTROLLER_NUM 2` in
ESP-IDF 5.5.2's `soc/esp32c6/include/soc/soc_caps.h`; the S3 has one), Wi-Fi
and BLE, and ESCargot Express already builds for it (`hwconf/devkits/hw_devkit_c6_*`).

## What the features MCU does

1. **Battery, like Leaf Spy.** Polls the Li-ion battery controller
   (0x79B → 0x7BB, KWP `21 NN` read groups) about once a second while the car
   is on, and while charging. Read requests and ISO-TP flow control only; no
   writes, resets or routines in the code at all. Waits about 15 s after
   ignition so it doesn't overlap the comma's own fingerprint queries on the
   same bus.
2. **Radar.** Listens on ITS CAN 1 (silent mode: no ACKs, no frames; the bus
   is already terminated at both ends) and keeps the radar's target frames.
   This replaces "transceiver 3 on ITS" in `docs/idea-usb-radar.md`; the
   F413 doesn't need a fourth controller or any radar code.
3. **Phone.** Battery and radar data over BLE / Wi-Fi to the ESCargot tool
   app (a package page), so no Leaf Spy and no dongle.
4. **Remote (later).** Express's hub relay and cellular modem driver would
   give remote battery and charging status: the dead-NissanConnect telematics
   project, without the TCU.

On Express this is a package (Lua or LispBM, as the BMS packages are), not
new firmware, except for one piece: Express drives one CAN node today
(`main/comm_can.c`, `twai_new_node_onchip`), and the second C6 controller
needs adding there.

## Getting the data to the comma

Through the gateway, which already transmits on Chassis CAN 2's car side
(panda bus 1):

- The ESP32 sends a compact summary (SOC, SOH, Hx, pack voltage and current,
  min / max cell voltage, temperatures; radar tracks) to the F413 over a
  UART.
- The F413 checks it and sends it on **fixed private IDs only**, numbered
  above (so lower priority than) 0x2B0 / 0x1C3 and the command IDs, with a
  rate cap. The ESP32 has no way to make it send anything else.
- The messages are ordinary DBC-defined CAN frames, so the openpilot fork
  parses them like any car message, and Cabana / `candump` read them too.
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
- A second TWAI node in Express's `comm_can.c`.
- Sleep current on constant 12 V while parked (the features MCU must sleep
  between charging checks).
- The comma side: an openpilot fork that parses the private IDs and logs them
  (a `custom.capnp` message, logged fully into qlogs so it uploads with every
  drive).
