# leaf-gw board: spec

An inline module that plugs in between comma's Nissan A car-harness cable and
the stock harness box, and puts the leaf-gw gateway on Chassis CAN without
cutting anything.

```text
car-harness cable ──18-pin──▶ [ leaf-gw board ] ──18-pin──▶ stock harness box ──OBD-C──▶ comma
```

> Bench and a dedicated test car only. This board sits on the brake path. The
> fail-open relay and its gating below are the safety design; don't change them
> without re-reading this file.

## Requirements

1. **Unpowered, reset or crashed = stock.** With no power, a held reset, a hung
   firmware or a tripped watchdog, Chassis CAN's two halves are joined by relay
   contacts, no termination is switched onto them, and every other pin passes
   straight through. The car and the comma
   behave exactly as if the board weren't there.
2. **Firmware compatible.** Same MCU and the same pins as the RetroPilot Ocelot
   gateway (`firmware/boards/gateway.h`), so `backends/panda/gw_panda.c` runs
   with no more than a pin-map change.
3. **No car or harness modification.** Both 18-pin sides use the connector system
   comma's harness uses.
4. **Assembled by the board house.** Every part on the board is available for
   JLCPCB assembly (LCSC part numbers in the BOM); hand work is limited to
   plugging in cables.
5. **Checked in CI.** ERC, DRC, schematic/PCB parity, the safety-net checks below
   and fab outputs all run in `nix flake check`.

## The 18-pin connector

From comma's open drawings ([Nissan A harness](https://github.com/commaai/hardware/blob/master/harness/v3/Nissan_A_Harness.pdf),
[box pinout](https://github.com/commaai/hardware/blob/master/harness/v3/open_pinout.pdf)).
Connector: Molex 501646-1800 (cable side), crimp 501647-1000. The board's input
is a vertical through-hole 501645-1820 header, which the harness cable plugs
into. The board reaches the box through a second 501645-1820 and a short cable
with a 501646-1800 on both ends, pin n to pin n, positions 9 and 11 left empty.
No such cable is sold off the shelf; order it made from a drawing (for example
LCSC's cable service).

| pin | signal | on this board |
|---|---|---|
| 1, 17 | GND | through; board ground |
| 2, 14 | IGN | through; board power input |
| 3, 5 | bus-0 termination loopback | through (the box's jumper) |
| 13, 15 | bus-2 termination loopback | through |
| 4 / 6 | CAN0_H / CAN0_L (V-CAN, car side) | through |
| 16 / 18 | CAN2_H / CAN2_L (V-CAN, ADAS side) | through, **tapped** by transceiver 3 |
| 9 / 11 | CAN1_H / CAN1_L, ADAS side (from the cable) | **to transceiver 1**, and relay common |
| 8 / 7 | CAN1_H / CAN1_L, car side (from the cable) | **to transceiver 2**, relay NC, and through to the box's 8 / 7 |
| 10, 12 | 12VIN | through (not wired on the Nissan A harness) |

On the box side, pins 9 / 11 are left unconnected: the box would otherwise join
them to 8 / 7 and short around the gateway. The comma's bus 1 then sees Chassis
CAN as the car receives it, which is what the openpilot follow check reads.

They are open twice over: J2 pins 9 and 11 are no-connects on the board
(`schematic/connectors.py`; `out/no_connects.csv`; held by `check_box_side` in
`checks/safety.py` and `check_copper_safety` in `checks/layout.py`), and the
box cable leaves positions 9 and 11 empty. A stock cable with all 18 positions
wired therefore still works; it gives up the second layer and leaves two open
stubs on the car-side pair (`ORDER.md`, "The board-to-box cable").

## Blocks

### MCU

STM32F413RGT6 (LQFP64), 8 MHz HSE crystal (the RetroPilot tree's `clock_init()`
assumes the Ocelot's 16 MHz; our board image sets its own PLL, `backends/panda/board_leaf_gw.h`),
BOOT0 with a pull-down and a test pad / button for ROM DFU, NRST with a pad,
SWD pads (SWDIO, SWCLK, NRST, 3V3, GND), and a Tag-Connect footprint for SWD
(see "SWD" below).

NRST has a 10 kΩ pull-up and 10 nF to GND, not the usual 100 nF: the MCU's own
resets drive NRST low for only 20 µs (DS11581 table 61), and NRST must get
below VIL in that time (figure 37, note 2) for those resets to reach the
watchdog line and drop the relay. NRST's rising edge is an RC edge (about
0.1 ms), far slower than the AND gate's 10 ns/V input limit; that is harmless
because the gate's other input, PB12, is held low by its pull-down while the
MCU is in reset, so the output stays low through the slow edge. Its falling
edges (watchdog, MCU reset) are fast.

STM32F413RGT6 is the "6" temperature range: 85 °C ambient at full power, 105 °C
at low power (DS11581 table 16). JLCPCB stocks no RG in range 7 (105 °C) or 3
(125 °C).

Pins, matching the Ocelot gateway:

| function | pin |
|---|---|
| CAN1 RX / TX (Chassis, ADAS side) | PB8 / PB9 |
| CAN2 RX / TX (Chassis, car side) | PB5 / PB6 |
| CAN3 RX / TX (V-CAN tap) | PA8 / PA15 |
| transceiver 1 / 2 / 3 standby (high = standby) | PC1 / PC13 / PA0 |
| ignition sense (IGN through a divider) | PA1 |
| relay enable, Q1 through the AND gate (high = energize) | PB12 |
| relay enable 2, Q2 (high = energize; ours, not the Ocelot's) | PC8 |
| coil sense, ADC1_IN8 (ours) | PB0 |
| watchdog kick | PC6 |
| USB D− / D+ | PA11 / PA12 |
| status LED | PC7 |
| SWO (ours, Tag-Connect pad 6) | PB3 |

PC8, PB0 and PB3 are free on the Ocelot pin map and none is a ROM bootloader
pin (next section). PC8 is on a different port from PB12, so one bad write to a
port register can't raise both relay enables.

#### ROM bootloader (DFU)

ST AN2606 Rev 71, section 40 (STM32F413xx/423xx, bootloader V9.x), table 88
and figure 50: after reset with BOOT0 high, the ROM loops over USART1
(RX PA10, no pull), USART2 (PD6, not on LQFP64), USART3 (RX PB11, not on
LQFP64), I2C1 (PB6/PB7), I2C2 (PF0/PF1, not on LQFP64), I2C3 (SCL PA8, SDA
PB4), I2C4 (PB15/PB14), SPI1 (PA4–PA7, internal pull-downs), SPI3 (PA15,
PC10–PC12, internal pull-downs), SPI4 (port E, not on LQFP64), CAN2 (RX PB5,
TX PB13, internal pull-ups, 125 kbit/s) and USB DFU (PA11/PA12, no external
pull-up needed), and the first interface that sees traffic wins. CAN and DFU
need the HSE (a multiple of 1 MHz, 4–26 MHz; our 8 MHz is the low value the
note recommends). Section 4.3 asks for the RX pins of unused interfaces to sit
at a known level, since a floating one can select its interface.

On this board:

- PA10 (USART1_RX, configured with no pull) has a 10 kΩ pull-up to 3V3
  (AN2606 figure 1 suggests 100 kΩ; 10 kΩ holds better against coupling and
  costs nothing on an unused pin).
- PB4 (I2C3_SDA, no pull) has a 10 kΩ pull-up: I2C3's SCL is PA8 = CAN3_RX,
  which toggles with V-CAN traffic, so a floating SDA is the one I2C bus here
  that could see a start condition. The other I2C pins are static (PB6 is
  held high by the TJA1042's TXD pull-up) or unused spares.
- PB13 (the bootloader's CAN2_TX, driven push-pull) is unconnected and must
  stay so: if the ROM ever picks CAN2 it can't transmit or acknowledge on
  Chassis CAN.
- PB5 (CAN2_RX) is driven by U3's RXD. With the MCU in the ROM, U3's STB
  (PC13) floats and the TJA1042's own pull-up holds it in standby, but its
  low-power receiver still passes bus activity to RXD, so Chassis CAN traffic
  can reach the bootloader's CAN2 at 125 kbit/s. A 500 kbit/s bus is unlikely
  to form a valid frame there, and a false pick only stalls DFU (nothing can
  transmit, see PB13), but there is no cheap gate for it, so the procedure is:
  **enter DFU on the bench (USB only, harness unplugged), or with the car off
  and its CAN asleep.** If DFU doesn't enumerate, reset with BOOT0 held again.
- The relay enables (PB12, PC8) are not bootloader pins; their pull-downs
  keep both coil switches off in the ROM, as in reset.

#### SWD

TP1–TP5 (SWDIO, SWCLK, NRST, 3V3, GND) stay. J4 is a Tag-Connect TC2030-NL
footprint (`Connector:Tag-Connect_TC2030-IDC-NL_2x03_P1.27mm_Vertical`, six
pads plus three NPTH alignment holes, no BOM line) for a TC2030-CTX-NL cable,
standard ARM Cortex pinout: 1 VCC (3V3), 2 SWDIO, 3 NRST, 4 SWCLK, 5 GND,
6 SWO (PB3). Keep its keep-out on both sides free of parts, the plug's
9.9 × 6.1 mm face centred on it free of every part but flat test pads, and
other nets' tracks 0.508 mm from its pads (`check_tag_connect`).

### CAN

Three TJA1042T/3 (VCC 5 V, VIO 3.3 V). TJA1042 is passive when unpowered, so an
unpowered board doesn't load either bus. Each port:

- split termination (2 × 60.4 Ω + 4.7 nF to GND), enabled by a solder jumper,
  default **open**. Whether a segment needs it is measured on the car
  (`HARDWARE.md`, termination step).
- On the two Chassis CAN ports the termination is also switched by relay
  contacts: the ADAS-side network hangs off K1's NO contacts and the car-side
  one off K2's (see "Fail-open relay"). Jumper closed and relay energized =
  terminated; relay released = no termination on the joined bus, whatever the
  jumpers say. Each half of the split bus then gets its own end point only
  while the gateway sits in between.
- The V-CAN port taps a bus that the car and the box already terminate, so it
  stays a plain jumper on the line with no relay: a tap in the middle of a bus
  never needs a terminator, and closing JP5 / JP6 there would load V-CAN to
  about 40 Ω. Leave them open unless the car measurement says otherwise.
- CAN ESD diode array (e.g. PESD2CAN class) at the connector side.
- 120 Ω differential routing.

### Fail-open relay

K1, an Omron G6K-2F-Y DC5 (DPDT signal relay, 5 V coil). Each pole's **NC**
contact joins the ADAS-side and car-side CAN1 line (H to H, L to L). Energized,
the bypass opens and only the gateway connects the two halves. Its **NO**
contacts (pole A pad 14 / pin 4, pole B pad 24 / pin 5) carry the ADAS-side
split termination, so energizing also terminates the ADAS-side segment (if its
jumpers are closed).

K2, a second G6K-2F-Y DC5, switches the car-side split termination: COM on
CAN1_CAR_H / L, NO to the termination jumpers, NC unused. Its coil is in
parallel with K1's (same +5V_IGN and RELAY_COIL_LO), so one driver and one
flyback diode serve both: 2 × 21.1 mA at 5 V (en-g6k.pdf p.3), well inside the
AO3400A's and the 1N4148W's ratings.

Pin map (en-g6k.pdf p.6, top view; KiCad pad names in brackets): 1 coil+ [A1],
2 NC A [12], 3 COM A [11], 4 NO A [14], 5 NO B [24], 6 COM B [21], 7 NC B [22],
8 coil− [A2].

Every G6K, including the -TR and Y variants, is rated −40 to +70 °C ambient
(en-g6k.pdf p.3); the G6KU is a latching relay and can't fail open. There is no
85 °C relay in this footprint at JLCPCB, so the board keeps the G6K and this
operating envelope: **rated to +70 °C ambient** (the relays), with the MCU and
the watchdog rated to 85 °C. Behind a windshield in summer the cabin exceeds
that; the board is not certified for it. Hot parts that misbehave fail toward
stock: a relay that drops out joins the bus and drops both terminations, a
watchdog or MCU that stops releases both relays.

The coils are switched on their low side by two N-MOSFETs in series,
RELAY_COIL_LO → Q1 → RELAY_MID → Q2 → GND, with the flyback diode across the
coils (+5V_IGN to RELAY_COIL_LO). Either FET off releases both relays, so a
single shorted FET can't hold them. They are energized only when **all** of
these hold:

1. the MCU drives relay enable (PB12) high, and
2. an independent hardware watchdog (TPS3828-33, open-drain) has been kicked
   within its timeout; its output goes low on timeout, and it also resets the
   MCU. Open-drain, because the STM32 drives NRST low itself on internal resets;
   a push-pull output would fight it. (1 AND 2, in U5, drive Q1's gate.)
3. the MCU drives relay enable 2 (PC8) high: Q2's gate, through 1 kΩ, with a
   100 kΩ pull-down at the gate, so Q2 is off in reset, in the ROM bootloader
   and unprogrammed.

Both FETs are AO3400A: Vgs(th) 0.65–1.45 V and Rds(on) under 48 mΩ at
Vgs 2.5 V (AOS datasheet), so 3.3 V gate drive (3.27 V at Q2's gate after the
1k/100k) is plenty. At 42 mA the pair drops under 4 mV.

**Coil sense.** RELAY_COIL_LO goes through 22 kΩ / 10 kΩ (10 nF on the tap) to
PB0 (ADC1_IN8): ×0.3125, so the buck's 5.54 V maximum reads 1.73 V and the
6.4 V flyback peak (5.54 V + the diode) 2.0 V; source impedance 6.9 kΩ, time
constant 69 µs. Released, the coils pull RELAY_COIL_LO to +5V_IGN (the
divider's 0.16 mA drops 18 mV across them): 1.59–1.73 V at the pin. Energized,
it reads about 0 V. Firmware conversion: RELAY_COIL_LO mV = raw × 3300 × 32 /
(4095 × 10). Firmware thresholds: above 1.0 V at the pin = released (coil low
side above 3.2 V), below 0.3 V = pulled down, in between = fault. The reading
means something only while +5V_IGN is up (ignition sense above its minimum);
on USB alone RELAY_COIL_LO sits at 0 V.

What firmware can tell from it, with each FET switched on its own:

| state commanded | expected | wrong reading means |
|---|---|---|
| both off | high | low: both FETs shorted (relays held), or +5V_IGN / both coils missing |
| Q2 only, ≤ 0.5 ms | high | low: Q1 shorted |
| Q1 only, ≤ 0.5 ms | high | low: Q2 shorted |
| both on | low | high: a FET, its gate drive, or both coils open; relays released |

The single-FET tests are pulses well under the relays' operate time, and with
the 69 µs filter a low reading shows within about 0.1 ms, so a shorted FET
found this way never pulls the relays in. One open coil (of the two in
parallel) doesn't show; neither does which FET is open. A divider on
RELAY_MID would show a shorted Q1 without a test pulse, but the pulses already
find both shorts, so the board leaves it out.

The watchdog's WDI is left floating when the MCU isn't driving it, which
disables its timer (TI SLVS165O, 7.3.4). That keeps ROM DFU and SWD reset-halt
usable; in those states PB12's pull-down holds the relay off. The firmware must
toggle the kick pin (PC6) at least every 0.9 s once it engages the relay.

Pull-downs keep both gates off while the MCU is in reset or unprogrammed
(PB12 and Q1's gate behind U5, Q2's gate directly).

Firmware order (not a board requirement, but the board must allow it): bring up
the transceivers, run the coil-sense self-test (both off, Q2 only, Q1 only),
then energize the relays, check coil sense reads low, then start forwarding.
While energized, a high coil-sense reading means the relays have dropped:
stop forwarding. On any fault, stop forwarding first, then release both
enables.

### Power

From IGN (harness pins 2 / 14), under 200 mA at 12 V in the worst case (both
relay coils, all three transceivers dominant):

- input fuse: PTC, mSMD050-60V (1812, 60 V, 0.5 A hold / 1 A trip at 25 °C),
- load-dump / transient TVS: SMBJ33A, unidirectional, after the fuse (reverse
  battery conducts it and trips the PTC). 33 V standoff clears a 24 V jump
  start and the ISO 16750-2 test 5b suppressed load dump (about 35 V); its
  53.3 V clamp stays under the buck's 65 V VIN / 60 V SHDN maximum,
- reverse-polarity protection: series SS210 Schottky,
- wide-input buck converter: LMR16006Y at 2.1 MHz (above the AM band), 6.8 µH
  (Isat 2.75 A, above the 1.6 A the datasheet asks for so current limit comes
  before saturation), 2 × 22 µF out, 2 × 2.2 µF 50 V X7R in. 28k / 4.7k on the
  0.765 V reference: 5.32 V typical, 5.11–5.54 V over VFB and 1 % resistors.
  +5V_SYS, one B5819W (D9) drop lower, stays in the TJA1042's 4.5–5.5 V
  range (about 4.66 V at 0.26 A, cold, to 5.39 V at light load, hot); the
  relay coils run from +5V_IGN (150 % of 5 V max). At 2.1 MHz the 80 ns
  minimum on-time limits regulation to inputs below about 28 V (5.3 V /
  (80 ns × 2.4 MHz)), so a jump start still regulates and a load-dump pulse
  above that makes the buck skip pulses,
- LDO 5 V → 3.3 V: MCP1700T-3302E/TT (−40 to +125 °C, 250 mA) for the MCU, VIO
  and the watchdog,
- ignition sense: 100k / 22k from VIN_PROT to PA1 with 100 nF and a clamp diode
  to 3V3. 12 V reads 2.16 V; 3.3 V full scale is 18.3 V at VIN_PROT. Firmware
  conversion: VIN_PROT mV = raw × 3300 × 122 / (4095 × 22),
- a power-good LED,
- test pads by the buck: VIN_PROT (TP7), +5V_IGN (TP8), +5V_SYS (TP9) and GND
  (TP10), bare copper like the SWD pads.

### USB

USB-C receptacle (USB 2.0 only), 5.1 kΩ CC pull-downs, ESD on D+/D−. USB VBUS
can power the logic on the bench through a diode-OR with the 5 V rail, so the
board can be flashed and used with Cabana without the car. The relay coil only
runs from the IGN-derived 5 V, so a board on USB alone stays in passthrough.

The VBUS side of the OR (D10) is an onsemi MBR120VLSFT1G (SOD-123FL, 20 V,
1 A): VF at most 0.275 V at 0.1 A and 0.315 V at 0.5 A (25 °C; 0.205 V /
0.270 V at 85 °C), against roughly 0.35–0.45 V for the B5819W it replaced.
+5V_SYS on USB alone, with VBUS at the USB minimum of 4.75 V: 4.46 V at the
worst case (0.26 A with all three transceivers dominant, datasheet maximum VF),
4.48 V at 0.1 A, about 4.55 V with typical VF; from a 5.0 V port, 4.71 V or
more. So the TJA1042's 4.5 V minimum holds with typical parts and any port at
4.8 V or above, not at every datasheet corner of a 4.75 V port. Highest:
5.25 V VBUS less about 0.1 V = 5.15 V. Its reverse leakage is the price
(0.6 mA at 20 V, 25 °C, 15 mA at 85 °C; far less at the 5 V it sees): on
ignition power with no USB host, VBUS floats up toward +5V_SYS. The buck side
(D9) keeps the B5819W so that, on USB alone, leakage doesn't lift +5V_IGN.

Entering ROM DFU: see "ROM bootloader (DFU)" under MCU.

## PCB

- 4 layers, 1.6 mm, JLCPCB standard capabilities: 0.127 mm (5 mil) track and
  space, 0.3 mm vias.
- Stack-up: signal / GND / power / signal. A solid GND plane under the CAN and
  USB pairs.
- CAN pairs as 120 Ω differential pairs; USB D+/D− as 90 Ω.
- 12 V input traces at least 0.5 mm; relay and power pins with thermal relief.
- K2 (the car-side termination relay) and the four power test pads (TP7–TP10,
  by the buck) came with the pre-order review; F1 went from 1206 to 1812.
- The buck is one tight group placed in board mm: catch diode at the SW pin,
  input caps (the 100 nF first) at VIN with their GND under the diode's
  anode, the inductor beside the diode, the feedback divider at the FB pin
  sensing at an output cap. Nothing but GND on B.Cu under the switch node and
  the inductor.
- The buck group's courtyards carry no copper but the buck's own nets (SW,
  FB, CB, SHDN, VIN_PROT, +5V_IGN, GND), on any layer; its input hot loop
  (C26, VIN, SW, D8, GND) stays under 15 mm².
- The ignition divider's top resistor sits at the 12 V source, its filter
  cap, bottom resistor and clamp at PA1; the long IGN_SENSE run keeps off the
  SWD lines. No VIN_PROT or IGN_FUSED copper within 3 mm of the MCU.
- Every listed supply pin reaches its decoupling cap within a stated copper
  path (MCU 5 mm through the plane, transceivers, U5/U6 and the buck's VIN
  3 mm, the LDO's VIN and VO 2.5 mm); the crystal and its load caps stay on
  F.Cu with no via.
- No via in, touching or within 0.1 mm of an SMD pad (JLC's mask dam). Every
  via on a 12 V net has a twin within 1.5 mm. GND stitching along the board edge about every 5 mm,
  and every outer GND pour island reaches the GND plane through two vias or
  more. Every diode and LED keeps a cathode mark on the silkscreen.
- Pass-throughs scripted, not autorouted: every non-CAN pass-through runs on
  B.Cu in pin order, so none crosses another; the 12 V pins reach J2 on a short
  In2 hop between J2's holes (its other pads have no inner rings), and IGN
  reaches J2 on an F.Cu lane in the board-edge strip (`routes.passthrough`).
- Size target: 75 × 50 mm at most (about 70 × 45 aimed for), both 18-pin
  connectors on the short edges, USB-C on a long edge. The first target,
  under 60 × 40 mm, was too dense to route: freerouting and the grid repair
  left 1–3 connections open on every run. At 70 × 45 one connection still
  stayed open, so the board is 75 × 50 mm.
- Mounting holes ×2; silkscreen with the pin-1 marks, the bus names, and
  "bench / test car only".

### Silkscreen branding

- A leaf, `art/leaf.svg` (Phosphor Icons' "leaf", fill weight, MIT; notice in
  `art/LICENSE-phosphor-icons`), about 10.5 mm wide on the top side, in
  exposed copper: one custom-shape pad with no net, its solder mask opened
  (0.05 mm inside the copper edge), so with an ENIG finish it is a gold leaf
  and the vein stays under mask. It sits on the one spot of the top side about
  11 mm square that no fixed copper, pad or courtyard crosses; being a pad,
  the routers and the GND pour keep clear of it. Convert the SVG by script:
  flatten the curves to polygons. Keep every line and gap at least 0.15 mm.
  `ORDER.md` asks for ENIG for this reason.
- Plain silkscreen text beside it: `leaf-gw`, the board revision, and
  `© 2026 Stephen Bouche · MIT`.
- The board first carried the ESCargot snail; the leaf replaced it as a better
  fit for a Leaf project.
- Knockout text (a filled silkscreen box with the letters left bare) for the
  bench warning on both sides and the two header names on the back.
- On the back, an ESD mark: a warning triangle with a paw cut out of it, drawn
  in code (`logo.esd_paw`, our own art, so MIT like the rest), about 8 mm wide.
- On the back, a QR code to <https://github.com/siigna/leaf-gw> (`logo.qr`;
  the URL in upper case so it fits version 2, 25 × 25 modules of 0.45 mm), dark
  modules left bare, so it reads dark-on-light on a dark mask. A white or
  yellow mask with black silkscreen needs the other polarity
  (`logo.QR_DARK_SILK = True`): zbar could not read the inverted code in the
  white-mask render.
- Functional labels next to their parts (`placement.LABELS`, placed by
  `build.labels` clear of pads, courtyards and other silkscreen): the
  termination jumpers by bus, SWD pads, BOOT0 pad and DFU button, status and
  power LEDs, USB, and which header is which. SWD's lower row is boxed in by
  parts, so it is named on a line above the upper row's labels.
- Mask colour is still open: `render.sh` renders both sides in every JLCPCB
  mask colour into `out/render/colors/`.

## Automated checks (the reviewer stand-in)

Nobody will review the layout by eye, so these run in `nix flake check` and must
all pass before any order:

1. **ERC** clean: SKiDL's ERC, errors and warnings (SKiDL can't generate a KiCad
   10 `.kicad_sch`, so there is no `kicad-cli sch erc`).
2. **DRC** clean against JLCPCB's rules (`kicad-cli pcb drc`), and **parity** by
   script: every PCB pad's net must match `out/leaf_gw.net`.
3. **Safety-net checks** (script, netlist-based):
   - every pass-through pin connects input to output and nothing else;
   - box-side pins 9 / 11 connect to nothing;
   - each relay NC contact joins the right ADAS-side and car-side line, and the
     relay common and NC nets are exactly as in the table above;
   - K1's NO contacts reach only the ADAS-side termination, through its
     jumpers; K2's COM sits on the car-side CAN1 lines, its NC is open and its
     NO contacts reach only the car-side termination; K2's coil is parallel
     to K1's;
   - fail-safe termination: with both relays de-energized and every jumper
     taken as closed, no resistor or capacitor reaches a CAN1 line; energized,
     each half reaches its own termination;
   - the coil path to GND runs through two FETs in series with nothing else
     on their midpoint; one gate is driven only by the AND of relay enable
     (PB12) and the watchdog output, the other only by PC8 through a series
     resistor, each gate with a pull-down, and nothing else on PC8;
   - the coil sense reaches the coils' low side only through its divider
     (one resistor from it, one to GND, a filter cap), scaled so 5.54 V reads
     under 90 % of 3.3 V and 5.11 V over 1 V;
   - ROM bootloader pins: PA10 and PB4 each have one pull-up to 3V3 and
     nothing else; PB13 is unconnected;
   - the Tag-Connect pads carry 3V3, SWDIO, NRST, SWCLK, GND and SWO (PB3)
     in the TC2030-CTX order;
   - no CAN line connects to power or ground except through termination parts
     and its ESD array.
4. **Layout checks** (script, PCB-based): differential pairs routed as pairs
   with length mismatch under 1 mm, no CAN or USB pair crossing a plane split,
   12 V track widths, every part on the top side for single-sided assembly,
   no via in or crowding a pad, twin vias on 12 V layer changes, GND
   stitching, cathode marks, 12 V kept off the MCU, nothing under the buck's
   switch node, only the buck's nets in its group, its hot loop, decoupling
   paths, the relays' termination chains in copper, the sense lines off the
   SWD lines, and test pad labels nearest their own pads.
5. **Fab outputs:** gerbers, drill, JLCPCB BOM and pick-and-place generated from
   the PCB, every BOM line with an LCSC number.
6. **Renders** of both sides, so a person (or I) can at least look at it.

## Phases

1. Spec (this file).
2. Schematic as code (SKiDL → KiCad netlist), BOM with LCSC numbers, ERC and
   safety-net checks in CI. Revised after the pre-order review (2026-11-27):
   TVS, PTC, buck frequency and feedback, LDO, ignition divider, NRST cap,
   relay-switched CAN1 terminations with a second relay, power test pads.
   Revised again (2026-11-28): second coil FET Q2 on PC8, coil sense on PB0,
   ROM-bootloader pull-ups, Tag-Connect SWD, low-VF USB OR diode. The layout
   (phase 3) follows it; it has not yet been redone for the 2026-11-28 parts.
3. Layout: placement by script, routing with freerouting, DRC, parity and layout
   checks in CI.
4. Fab outputs, a first order of about 5 assembled boards.
5. Bring-up: firmware pin-map port, bench tests from `HARDWARE.md`. Firmware done, not yet run on a board: the `leaf_gw_board` image and the host-tested relay/watchdog supervisor in [`backends/panda/`](../../backends/panda/README.md); bench steps in [`BRINGUP.md`](../../backends/panda/BRINGUP.md).
6. Enclosure: a 3D-printed case generated by code from the board's own files
   (outline, holes, part positions, and hulls of the parts' KiCad 3D models;
   manifold3d in nix), with cutouts for both headers, USB-C and the LEDs, a
   DFU pinhole, standoffs on the mounting holes, and checks for board/case
   interference, minimum wall thickness and connector clearance. Print in ASA or
   PETG, not PLA: a cabin behind the windshield gets hotter than PLA's ~55 °C
   softening point, and the relay is only rated to +70 °C.
   Printable by anyone: no supports, flat on the bed, fits a small (≤ 180 mm)
   bed, and fine in PETG on an open printer. Ship STL plus a pre-oriented 3MF;
   ASA wants an enclosed printer (tested target: Bambu H2D), and print services
   (e.g. JLC3DP) can print it for people without one. Done in
   [`hardware/enclosure/`](../enclosure/README.md); not yet printed.
