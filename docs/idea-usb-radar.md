# Idea: free CAN3 for the radar

Today transceiver 3 taps V-CAN (ADAS CAN, M2 1/2) to read openpilot's
0x2B0 / 0x1C3 commands. Two ways to get the commands to the gateway without
that tap, which would leave transceiver 3 free to listen to **ITS CAN 1**
(M2 6/7), where the front radar (distance sensor) talks to the ADAS unit
(`docs/esm-findings.md`). All suggested by Sathans on Discord: USB on
2026-12-03, private IDs on Chassis CAN 2 and the radar sent back the same way
on 2026-12-04.

**Plan: one CAN link to the comma, no USB.** Option A (commands in under
private IDs on Chassis CAN 2) works on rev A hardware as built. Rev B adds the
radar: transceiver 3 listens to ITS CAN 1 and the gateway forwards the radar's
frames to the comma under private IDs on the same bus. Option B, USB, is
dropped (comma no longer sells USB pandas) and kept below only for the record.

## Why free CAN3 at all

- opendbc's Nissan port sets `radarUnavailable = True`: openpilot drives the
  Leaf on vision only. Radar lead distance would help exactly the
  longitudinal control leaf-gw adds.
- Either option also stops openpilot putting 0x2B0 / 0x1C3 on V-CAN, the bus
  the comma steers on.

## Option A (preferred): commands under private IDs on Chassis CAN 2

The comma's panda bus 1 is already on Chassis CAN 2's car side: box pins 8 / 7
carry the car-side half, shared by the chassis control module (CCM), our
transceiver 2 and the comma (that's how the comma logged our cars' 0x2B0 /
0x1C3). So openpilot sends its commands on bus 1 under private IDs, and the
gateway reads them on transceiver 2. No CAN3 tap, no USB, no hardware change.

**IDs.** Only five IDs appear on bus 1: 0x1C3 and 0x2B0 at about 100 Hz,
0x288, 0x28E and 0x28F at about 50 Hz. Seen across our car's first three
drives (qlogs, about 70 minutes) and confirmed at full rate on the rlogs of
three segments of the first drive (2026-12-04). Private IDs in the 0x6xx range
(for example 0x6B0 / 0x6C3) don't collide and lose arbitration to every car
frame.

**The trade-off.** The current design keeps the comma from *transmitting* on
the brake-side bus (README: "it never puts the comma on Chassis CAN"). The
electrical exposure doesn't change: the comma's transceiver is already on
that bus, listening and ACKing, so a stuck-dominant comma transceiver could
already disturb it. What's new is logical: a panda or openpilot bug that sent
a *real* 0x2B0 / 0x1C3 on bus 1 would reach the CCM without passing the
gateway. Required with this option:

1. The panda safety patch allows on bus 1 only the two private IDs, at their
   expected rate, and never 0x2B0 / 0x1C3 (or any other ID seen on the bus).
2. The private frames carry a rolling counter and checksum; the gateway
   rejects stale, repeated or malformed ones and falls back to stock, as it
   does on a lost command today.
3. The gateway never forwards the private IDs to the ADAS side (on fail-open
   the relay joins the halves and they'd reach the ADAS unit as unknown IDs;
   harmless, but check on the bench).
4. Bench check that the CCM ignores the private IDs: no fault codes, no change
   in its own traffic.
5. README's safety statement and `docs/architecture.mmd` change with it.

**On rev A** transceiver 3 stays wired to V-CAN (box 16 / 18), so the radar
still needs rev B's ITS-CAN tap; option A can be the command path on rev A
anyway, with transceiver 3 listening to V-CAN or idle.

## Rev B: the radar back to the comma over Chassis CAN 2

`docs/rev-b.md` now puts the ITS listener on a separate features MCU (an
ESP32-C6 with two CAN controllers) that hands the radar data to the gateway,
which sends it to the comma as below; the F413 then needs no ITS transceiver.

Transceiver 3 moves from V-CAN to ITS CAN 1 (M2 6 / 7, ADAS unit ↔ front
radar ↔ terminator E58). The gateway forwards the radar's frames onto the
car-side half of Chassis CAN 2, where the comma reads them on bus 1, and a
Leaf `radar_interface` in opendbc turns them into tracks.

- **Listen-only on ITS.** Transceiver 3's CAN controller runs in silent mode:
  no ACKs, no frames. ITS CAN 1 is already terminated at both ends (inside
  the ADAS unit and E58), so the tap adds no terminator.
- **Forward only the radar's target IDs, re-numbered into a private range,**
  not the whole bus (the lane camera's traffic is on ITS too).
- **The brake frames always win.** Chassis CAN 2 carries about 350 frames/s
  today (0x1C3 / 0x2B0 at 100 Hz, 0x288 / 0x28E / 0x28F at 50 Hz), roughly 9 %
  at 500 kbit/s and about 130 bits a frame (bit rate not yet confirmed from
  the logs). Forwarded frames get IDs numbered above 0x2B0 / 0x1C3 and above
  the command IDs, so they lose arbitration to all of them, plus a rate cap so
  the bus stays well under half load. The radar's own frame rate is unknown
  until the ITS capture.
- **Gateway down = no radar, not a fault.** If the gateway dies or is in
  fail-open, the forwarded frames stop; openpilot must fall back to vision
  only (as today, `radarUnavailable`), not disengage.
- **The CCM bench check** (option A, item 4) covers these IDs too.
- **Reaching pins 6 / 7.** comma's harness passes M2 6 / 7 through and never
  brings them to the 18-pin box. Two ways:
  - our own car-harness cable (TE 1717112-2 to the ADAS unit, TE 1376103-2 to
    the car, Molex 501646-1800 to the board) that also carries 6 / 7 onto
    18-pin positions 10 / 12, which the Nissan A harness leaves unwired; rev B
    taps 10 / 12 instead of passing them to the box. One harness, but it
    replaces comma's cable, which bends `hardware/board/SPEC.md`'s "no car or
    harness modification" requirement;
  - a small inline Y-adapter at the ADAS connector, with a separate lead to
    the board. Leaves comma's cable alone, adds a connector pair.

## Option B (dropped): commands over USB

comma no longer sells USB pandas (Sathans, 2026-12-04), which takes away the
ready-made path this option leaned on. Kept for the record. Connect the gateway to the comma by USB as a second panda and send the
commands that way. The firmware has a hook for it: `TGW_USB` in
`backends/panda/README.md` ("a USB control link instead of CAN3"). It would
also let the comma read the gateway's state directly. Costs:

1. **Upstream pandad is single-panda.** At openpilot fc05bc9 (2026-11-24)
   `pandad_main_thread` connects to `serials[0]` only; the old multi-panda
   bus offsets are gone. Needs a fork patch (second panda, its buses, its
   safety mode) carried forever. `Panda.list()` also lists USB pandas, so an
   Ocelot that looks like a panda could be picked as *the* panda, or flashed by
   pandad's recovery path.
2. **A path from the comma into the brake-path MCU.** Over USB the panda
   bootstub's soft flasher accepts new firmware, so a bug or bad update on the
   comma could reflash the gateway. Required: no USB flashing in our image
   (ROM DFU by button only), our own USB VID/PID so pandad never treats it as
   its panda, and the same arbitration and watchdog as the CAN path. It also
   puts a USB stack into firmware kept headless on purpose.
3. **A free USB port on the comma:** there is one. Per Sathans (Discord,
   2026-12-03), the comma 3X and comma four both have an extra USB port, used
   for "chestnut", and it should take an Ocelot or second panda too; so does
   the comma 3 (Cmarte17, 2026-12-04: "jetlink/chestnut support", same SD845).
   "Chestnut" appears to be the USB GPU accessory: tinygrad's
   [asm2464pd-firmware](https://github.com/tinygrad/asm2464pd-firmware)
   (read at aa25d20) drives a GPU over USB through an ASM2464PD
   USB4-to-PCIe bridge (`USBGPU.md`); the name itself isn't in that repo. So
   the gateway would share the port with it, and needs a hub if both are
   used. The gateway is a full-speed (12 Mbit/s) device; a GPU wants the
   port's full USB3 bandwidth, so the hub must not slow the GPU's link. Not
   yet checked here: that a panda-type device on that port enumerates as a
   USB panda, which still leaves cost 1.

## Common to every route to the radar

- **Rev A can't reach ITS-CAN.** Transceiver 3 is wired to box pins 16/18.
  ITS CAN 1 is on ADAS M2 6/7, which comma's harness passes through and never
  brings to the 18-pin box. Rev A would need a bodge; rev B the tap above.
- **No Leaf radar DBC.** The radar's target messages have to be decoded from
  captures before the radar part is worth building.

## Staging

1. Rev A firmware: option A as the command path (private IDs on bus 1, with
   the panda safety patch and the checks above), once the bench shows the CCM
   ignores the private IDs. Until then the V-CAN tap as built.
2. Read-only spike: capture ITS CAN 1 (Ocelot, listen-only, at M2 6/7) and see
   whether target distance / relative speed decode, and measure the radar's
   frame rate (it sets the forwarding budget). If they don't decode, the
   radar part stops here.
3. If they do, rev B: transceiver 3 listen-only on ITS CAN 1, the harness
   choice above, radar frames forwarded under private IDs on Chassis CAN 2,
   a Leaf `radar_interface`.
