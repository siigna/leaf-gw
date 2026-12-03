# Idea (back burner): commands over USB, CAN3 on the radar

Suggested by Sathans on Discord, 2026-12-03. Not planned for rev A.

## The idea

Today transceiver 3 taps V-CAN (ADAS CAN, M2 1/2) to read openpilot's
0x2B0 / 0x1C3 commands. Instead, connect the gateway to the comma by USB as a
second panda and send the commands that way. Transceiver 3 is then free to
listen to **ITS CAN 1** (M2 6/7), where the front radar (distance sensor)
talks to the ADAS unit (`docs/esm-findings.md`).

## Why it's worth keeping

- opendbc's Nissan port sets `radarUnavailable = True`: openpilot drives the
  Leaf on vision only. Radar lead distance would help exactly the
  longitudinal control leaf-gw adds.
- Nothing extra on V-CAN: today openpilot's commands ride the bus the comma
  already steers on.
- The comma could read the gateway's state directly (logging, UI).
- The firmware already has a hook: `TGW_USB` in `backends/panda/README.md`
  ("a USB control link instead of CAN3").

## What it costs

1. **Upstream pandad is single-panda.** At openpilot fc05bc9 (2026-11-24)
   `pandad_main_thread` connects to `serials[0]` only; the old multi-panda
   bus offsets are gone. Needs a fork patch (second panda, its buses, its
   safety mode) carried forever. `Panda.list()` also lists USB pandas, so an
   Ocelot that looks like a panda could be picked as *the* panda, or flashed by
   pandad's recovery path.
2. **A path from the comma into the brake-path MCU.** Today the comma can only
   put frames on a bus the gateway judges. Over USB the panda bootstub's soft
   flasher accepts new firmware, so a bug or bad update on the comma could
   reflash the gateway. Required: no USB flashing in our image (ROM DFU by
   button only), our own USB VID/PID so pandad never treats it as its panda,
   and the same arbitration and watchdog as the CAN path. It also puts a USB
   stack into firmware kept headless on purpose.
3. **Rev A can't reach ITS-CAN.** Transceiver 3 is wired to box pins 16/18.
   ITS CAN 1 is on ADAS M2 6/7, which comma's harness passes through and never
   brings to the 18-pin box. Rev A would need a bodge; rev B a tap connector.
4. **No Leaf radar DBC.** The radar's target messages have to be decoded from
   captures before any of this is worth building.
5. **A free USB port on the comma:** there is one. Per Sathans (Discord,
   2026-12-03), the comma 3X and comma four both have an extra USB port, used
   for "chestnut", and it should take an Ocelot or second panda too.
   "Chestnut" appears to be the USB GPU accessory: tinygrad's
   [asm2464pd-firmware](https://github.com/tinygrad/asm2464pd-firmware)
   (read at aa25d20) drives a GPU over USB through an ASM2464PD
   USB4-to-PCIe bridge (`USBGPU.md`); the name itself isn't in that repo. So
   the gateway would share the port with it, and needs a hub if both are
   used. The gateway is a full-speed (12 Mbit/s) device; a GPU wants the
   port's full USB3 bandwidth, so the hub must not slow the GPU's link. Not
   yet checked here: that a panda-type device on that port enumerates as a
   USB panda, which still leaves cost 1 (pandad talks to one panda).

## Staging

1. Rev A as built: V-CAN tap, headless.
2. Read-only spike: capture ITS CAN 1 (Ocelot, listen-only, at M2 6/7) and see
   whether target distance / relative speed decode. If not, stop here.
3. If they do, rev B: USB control link (own VID/PID, no USB flashing),
   transceiver 3 on an ITS-CAN tap connector, a pandad patch, a Leaf
   `radar_interface`.
