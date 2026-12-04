# Idea: free CAN3 for the radar

Today transceiver 3 taps V-CAN (ADAS CAN, M2 1/2) to read openpilot's
0x2B0 / 0x1C3 commands. Two ways to get the commands to the gateway without
that tap, which would leave transceiver 3 free to listen to **ITS CAN 1**
(M2 6/7), where the front radar (distance sensor) talks to the ADAS unit
(`docs/esm-findings.md`). Both suggested by Sathans on Discord: USB on
2026-12-03, private IDs on Chassis CAN 2 on 2026-12-04.

**Option A, private IDs on Chassis CAN 2, is preferred**: it works on rev A
hardware as built and needs no USB. Option B, USB, is kept below for the
record.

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

## Option B: commands over USB

Connect the gateway to the comma by USB as a second panda and send the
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
   for "chestnut", and it should take an Ocelot or second panda too.
   "Chestnut" appears to be the USB GPU accessory: tinygrad's
   [asm2464pd-firmware](https://github.com/tinygrad/asm2464pd-firmware)
   (read at aa25d20) drives a GPU over USB through an ASM2464PD
   USB4-to-PCIe bridge (`USBGPU.md`); the name itself isn't in that repo. So
   the gateway would share the port with it, and needs a hub if both are
   used. The gateway is a full-speed (12 Mbit/s) device; a GPU wants the
   port's full USB3 bandwidth, so the hub must not slow the GPU's link. Not
   yet checked here: that a panda-type device on that port enumerates as a
   USB panda, which still leaves cost 1.

## Common to both

- **Rev A can't reach ITS-CAN.** Transceiver 3 is wired to box pins 16/18.
  ITS CAN 1 is on ADAS M2 6/7, which comma's harness passes through and never
  brings to the 18-pin box. Rev A would need a bodge; rev B a tap connector.
- **No Leaf radar DBC.** The radar's target messages have to be decoded from
  captures before the radar part is worth building.

## Staging

1. Rev A firmware: option A as the command path (private IDs on bus 1, with
   the panda safety patch and the checks above), once the bench shows the CCM
   ignores the private IDs. Until then the V-CAN tap as built.
2. Read-only spike: capture ITS CAN 1 (Ocelot, listen-only, at M2 6/7) and see
   whether target distance / relative speed decode. If not, the radar part
   stops here.
3. If they do, rev B: transceiver 3 on an ITS-CAN tap connector, a Leaf
   `radar_interface`. Option B only if option A turns out not to work.
