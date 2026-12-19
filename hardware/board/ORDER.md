# Ordering the board (JLCPCB)

Everything JLCPCB needs is generated in `out/fab/` by `layout/fab.py` and
checked by `check_layout.sh`. Order only from a commit where
`nix flake check` passes.

> Bench and a dedicated test car only (see `SPEC.md`).

## Files

| upload step | file |
|---|---|
| PCB (Gerber) | `out/fab/leaf_gw-gerbers.zip` |
| Assembly: BOM | `out/fab/leaf_gw-bom.csv` |
| Assembly: pick and place (CPL) | `out/fab/leaf_gw-cpl.csv` |

`out/fab/leaf_gw-cpl-corrections.csv` lists what `fab.py` changed in each
part's rotation and where the number came from. It is for checking, not for
upload.

## PCB options

| option | choose | why |
|---|---|---|
| Base material | FR-4 | |
| Material type | FR4-TG155 if offered, else TG135 | margin for reflow and a hot cabin; keep whichever still offers the JLC04161H-7628 stackup (below) |
| Different design | 1 | |
| Delivery format | single PCB | 75 × 50 mm assembles without a panel |
| Layers | 4 | |
| Dimensions | 75 × 50 mm (read from the Gerbers) | |
| PCB qty | 5 | the first batch: bring-up and spares |
| Thickness | 1.6 mm | |
| Specify stackup (impedance) | **yes: JLC04161H-7628** | the CAN (120 Ω) and USB (90 Ω) pair geometry is calculated for this stackup (`layout/impedance.py`); "no" leaves the stackup to JLC |
| Impedance control | no requirement | with the stackup fixed, the drawn widths give the impedance; a ±10% guarantee is extra cost and coupon testing that CAN at 500 kbit/s and full-speed USB don't need |
| Specify layer sequence | no | the Gerbers name each layer |
| Solder mask colour | purple | the colour previews are in `out/render/colors/` |
| Silkscreen | white | |
| Surface finish | **ENIG** | the leaf on the top is exposed copper and reads as gold only with ENIG; HASL leaves it lumpy and silver |
| Gold thickness | 1 µ″ | ENIG's standard; thicker gold is for edge connectors that wear, which this board has none of |
| Outer copper | 1 oz | |
| Inner copper | 0.5 oz | the In2 checks assume 15.2 µm inner copper |
| Via covering | tented or plugged | drawn tented (no mask openings on vias); plugged is as good |
| Via plating method | not specified | |
| Min via hole / diameter | the 0.3 mm option (no upgrade needed) | the board's vias are 0.3 / 0.6 mm |
| Board outline tolerance | ±0.2 mm (regular) | the case leaves 0.5 mm around the board |
| Mark on PCB (order number) | remove it, or specify a location | JLC's default spot may land on the silkscreen or the leaf |
| Confirm production file | yes, on the first order | approve JLC's processed files: catches a missed stackup, a mark left on, a misread layer |
| Electrical test | flying probe, full | |
| Gold fingers, castellated, press-fit, edge plating, blind slots, UL marking, backdrill, humidity card | no | none of them are used |

If JLC doesn't offer purple with ENIG for this stackup, pick another mask
colour from the previews. Don't drop ENIG.

## Assembly options

| option | choose | why |
|---|---|---|
| PCBA type | Standard | the two 18-pin headers are through-hole; Economic doesn't place them |
| Assembly side | top | every part is on the top (`check_top_side`) |
| PCBA qty | 5 (or 2 to start) | |
| Edge rails / fiducials | added by JLCPCB | the board has no fiducials of its own |
| Depanel boards and edge rails before delivery | **yes** | otherwise the rails arrive attached; leftover breakaway tabs can keep the board out of the case (0.5 mm clearance) |
| Confirm parts placement | **yes**, on the first order | JLC's engineer sends the placement to approve: check the table below there |
| Photo confirmation | yes, if it's cheap | photos of the built boards before they ship |
| Parts selection | by customer | every BOM line has an LCSC number |
| Solder paste | high temp (lead-free) | |
| Bake components, nitrogen reflow, special stencil | no | JLC handles the moisture-sensitive parts |
| Board cleaning | optional | flux residue only |
| Flying probe / function test (assembly) | no | the bare-board electrical test covers the copper; `backends/panda/BRINGUP.md` is the function test |
| Conformal coating | **no** | it would cover the termination jumpers and the SWD and test pads |
| Stencil / fixture storage, assembly remark | no | |
| Packaging | antistatic bubble film | |
| Through-hole parts (J1, J2) | assembled by JLCPCB | or leave them off and hand-solder: 2 × 18 pins |

### At the BOM step

- Every line has an LCSC number. Check each shows in stock. The ones to
  watch are the extended parts with low stock: STM32F413RGT6 (C468260, sold
  out at JLC on 2026-11-27), the Molex headers (C504976), the G6K-2F-Y relays
  (C2982926, two per board now) and the TJA1042T/3 (C132227).
- U1 (STM32F413RGT6): buy them into your JLC parts library first, then at
  this step set U1 to use your own (private) parts, not JLC's open stock.
- If one is out of stock, stop and swap it in the schematic (`schematic/`).
  Don't let JLC substitute.

### At the placement preview (and the placement confirmation)

The CPL rotations for these parts come from community tables, not from each
part's own footprint. Check each against its pin 1 / orientation mark in the
preview:

| part | what to check |
|---|---|
| U1 (STM32, LQFP-64) | pin 1 dot at the board's pin 1 mark |
| K1 (relay) | the relay's pin 1 mark at the footprint's pin 1 |
| U7, U9 (SOT-23-6) | pin 1 at the footprint's pin 1 dot; U7 is now the LMR16006Y (C290195), whose 180 rotation is untested (the X part's was confirmed) |
| U8 (SOT-23-3, MCP1700) | pin 1 at the footprint's pin 1 mark (a new part, 180 rule untested for it) |
| K2 (second relay) | its pin 1 mark at the footprint's pin 1, as K1 |
| F1 (1812 PTC), L1 (6.8 µH) | centred on their pads (new footprints / parts) |
| D10 (MBR120VLSF, SOD-123FL) | cathode band at pad 1, the +5V_SYS end. Reversed, it back-feeds the USB host's VBUS and the board is dead on USB alone |
| Q2 (second relay FET, SOT-23) | pin 1 mark at the footprint's pin 1, as Q1 |
| J1, J2 (Molex headers) | the body over its 18 holes; the locator peg on the hole outside the pin 1/2 column |

Also check polarity on every diode, LED and ESD array: the cathode band, or
the pin 1 mark, on the footprint's mark. If something is off, fix it in
`layout/fab.py`, not in JLC's editor. Otherwise the next order has the same
error.

## The board-to-box cable (make it yourself, or have it made)

The board reaches the stock harness box through J2 and a short cable. This
cable is not sold off the shelf. To have a cable shop make it, send them
[`cable/drawing.png`](cable/drawing.png): the cavity map, positions 9 and 11
empty, the twisted pairs and the 100 % test, one image (regenerate with
`python3 cable/drawing.py`, then `rsvg-convert -w 1600 cable/drawing.svg -o
cable/drawing.png`). To make it yourself:

- 2 × Molex **501646-1800** receptacle housing (iGrid, 18 circuits).
- 32 × Molex **501647-1000** crimp terminals (AWG 22–26): 16 per housing, plus spares.
- AWG 24–26 stranded wire with insulation OD 0.95–1.50 mm (the 501647 limit;
  UL1007 24 AWG is about 1.4 mm). Twist the CAN pairs: 4/6, 16/18 and 8/7.
- Crimp tool: Molex's hand tool for 501647 is 578021-5300. A generic
  open-barrel crimper for 2.0 mm terminals (Engineer PA-09 class) also
  works, with care.
- Find cavity n by the numbers molded on the housing. Looking at the wire
  side with the latch up, cavity 1 is bottom-right and cavity 2 top-right
  (as in comma's `Nissan_A_Harness.pdf`); odd numbers run along the bottom
  row, even along the top.
- Wire pin n to pin n. **Leave positions 9 and 11 empty at both ends.** The
  box would otherwise join the ADAS-side and car-side Chassis CAN halves
  around the gateway (`SPEC.md`, "The 18-pin connector").
- Keep it short (10–15 cm). Don't bundle the wires within 35 mm of either
  housing (Molex application spec).
- Before use, with a meter:
  - every pin n reaches pin n;
  - no two pins touch;
  - 9 and 11 are open.
- On the board, with both cables plugged in and the board unpowered:
  J1.9 to J1.8 and J1.11 to J1.7 read continuous through the relay's NC
  contacts (that is the fail-safe bypass).
- Don't swap the cables. The car-harness cable goes into J1 (CAR HARNESS),
  this cable into J2 (TO BOX). Swapped, the cable's pins 9/11 land on J2's
  empty pads and the ADAS unit loses Chassis CAN even with the board off.

**A stock straight-through cable (all 18 positions wired) also works in J2.**
The board itself leaves J2 pins 9 and 11 open, so the cable cannot join the
two Chassis CAN halves around the gateway:

- the schematic marks both pins no-connect
  ([`schematic/connectors.py`](schematic/connectors.py), `nc(j2[9])` and
  `nc(j2[11])`; listed in [`out/no_connects.csv`](out/no_connects.csv));
- in the netlist ([`out/leaf_gw.net`](out/leaf_gw.net)) `CAN1_ADAS_H` and
  `CAN1_ADAS_L` reach J1 pins 9 and 11 and no J2 pin;
- `nix flake check` fails if that changes: `check_box_side` in
  [`checks/safety.py`](checks/safety.py) (netlist) and `check_copper_safety` in
  [`checks/layout.py`](checks/layout.py) (no track or zone may touch the J2.9
  or J2.11 pad).

What the empty positions add is a second layer: with them the box's 9 / 11
stay open even on a board with a defect at those two pads. With a fully wired
cable:

- do the check in [`BRINGUP.md`](../../backends/panda/BRINGUP.md) step 1 on
  every board ("J2-9 and J2-11 connect to nothing"): meter each of the two
  pads against the other and against its neighbours 7, 8, 10 and 12;
- wires 9 and 11 hang off the car-side Chassis CAN as open stubs the length of
  the cable, because the box joins its 9 / 11 to 8 / 7 (`SPEC.md`, "The
  18-pin connector"). Keep the cable short, as above;
- to turn it into the cable above, cut wires 9 and 11 flush at both housings.

## The case

See `../enclosure/README.md`. You need 2 × M2 × 10 pan-head self-tapping
screws for plastic, plus the printed tray and lid.
