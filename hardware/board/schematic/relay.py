"""Fail-open relay and its gating (SPEC.md "Fail-open relay").

K1 de-energized: each pole's NC contact joins the ADAS-side and car-side
Chassis CAN line (pole A = H, pole B = L), so the car runs stock. The coil is
energized only while RELAY_EN (PB12) is high AND the watchdog's RESET output
(on NRST) is high (Q1), and RELAY_EN2 (PC8) is high (Q2, in series with Q1).
Omron G6K-2F-Y terminals (en-g6k.pdf p.6): 1 coil+, 8 coil-, 3/6 COM, 2/7 NC,
4/5 NO; KiCad's symbol/footprint call them A1, A2, 11/21, 12/22, 14/24.

The NO contacts switch the CAN1 split terminations (can.py): K1's put the
ADAS-side termination on CAN1_ADAS, and K2, a second G6K-2F-Y with its coil in
parallel with K1's, puts the car-side one on CAN1_CAR. De-energized, both
terminations hang off open contacts and the joined bus sees neither.
"""

from skidl import Pin

from nets import nc
from parts import part


def build(n):
    k = part("RELAY", ref="K1")
    k["11"] += n.CAN1_ADAS_H  # pole A COM (datasheet pin 3)
    k["12"] += n.CAN1_CAR_H   # pole A NC  (pin 2)
    k["21"] += n.CAN1_ADAS_L  # pole B COM (pin 6)
    k["22"] += n.CAN1_CAR_L   # pole B NC  (pin 7)
    k["14"] += n.K1_NO_A      # pole A NO (pin 4): ADAS-side termination, H leg
    k["24"] += n.K1_NO_B      # pole B NO (pin 5): ADAS-side termination, L leg
    k["A1"] += n.P5V_IGN       # coil+ only from IGN, so USB power alone stays in passthrough
    k["A2"] += n.RELAY_COIL_LO

    # K2: car-side termination switch, coil in parallel with K1 (one driver,
    # one flyback diode: 2 x 21.1 mA, en-g6k.pdf p.3)
    k2 = part("RELAY", ref="K2")
    k2["11"] += n.CAN1_CAR_H  # pole A COM
    k2["14"] += n.K2_NO_A     # pole A NO: car-side termination, H leg
    k2["21"] += n.CAN1_CAR_L  # pole B COM
    k2["24"] += n.K2_NO_B     # pole B NO: car-side termination, L leg
    nc(k2["12"], "K2 NC, pole A: de-energized = no car-side termination")
    nc(k2["22"], "K2 NC, pole B: de-energized = no car-side termination")
    k2["A1"] += n.P5V_IGN
    k2["A2"] += n.RELAY_COIL_LO

    flyback = part("D_1N4148W")
    flyback["K"] += n.P5V_IGN
    flyback["A"] += n.RELAY_COIL_LO

    # two low-side switches in series: either one off releases both relays, so
    # one shorted FET can't hold them (Q1 gated by U5, Q2 by RELAY_EN2 alone)
    q = part("NMOS", ref="Q1")
    q["D"] += n.RELAY_COIL_LO
    q["S"] += n.RELAY_MID
    q["G"] += n.RELAY_GATE
    r = part("R_100k")  # gate pull-down: off while the AND gate is unpowered
    r[1] += n.RELAY_GATE
    r[2] += n.GND

    gate = part("AND", ref="U5")
    gate[1] += n.RELAY_EN   # A: MCU relay enable
    gate[2] += n.NRST       # B: watchdog RESET (open drain, shared with MCU NRST)
    gate[4] += n.RELAY_GATE
    gate["VCC"] += n.P3V3
    gate["GND"] += n.GND
    c = part("C_100n")
    c[1] += n.P3V3
    c[2] += n.GND
    r = part("R_100k")  # RELAY_EN pull-down: PB12 floats in reset / unprogrammed
    r[1] += n.RELAY_EN
    r[2] += n.GND

    # Watchdog: RESET goes low for ~200 ms if WDI has no edge for 0.9-2.5 s
    # (SLVS165O 6.8). Open drain on NRST, so the MCU's own resets also drop
    # the relay. WDI has no pull on purpose: floating (MCU in reset, ROM DFU,
    # SWD reset-halt) disables the timer (SLVS165O 7.3.4), so the board can be
    # flashed; PB12's pull-down keeps the relay off in those states.
    wdt = part("WDT", ref="U6")
    wdt[1].func = Pin.types.OPENCOLL  # TPS3828: open-drain RESET (the TPS3823 symbol says push-pull)
    wdt[1] += n.NRST
    wdt["GND"] += n.GND
    wdt[3] += n.P3V3        # MR unused: tie to VDD (pin table)
    wdt["WDI"] += n.WDT_KICK
    wdt[5] += n.P3V3
    c = part("C_100n")
    c[1] += n.P3V3
    c[2] += n.GND


def build_second_switch(n):
    """Q2 (in series with Q1, gated by RELAY_EN2 alone) and the coil sense.
    board.py builds this last so the earlier blocks keep their designators."""
    q2 = part("NMOS", ref="Q2")
    q2["D"] += n.RELAY_MID
    q2["S"] += n.GND
    q2["G"] += n.RELAY_GATE2
    r = part("R_1k", ref="R21")  # series: edge rate / ESD into PC8
    r[1] += n.RELAY_EN2
    r[2] += n.RELAY_GATE2
    r = part("R_100k", ref="R22")  # Q2 gate pull-down: PC8 floats in reset / ROM DFU / unprogrammed
    r[1] += n.RELAY_GATE2
    r[2] += n.GND

    # coil sense: RELAY_COIL_LO (~5 V released, ~0 V energized) to PB0 / ADC1_IN8.
    # 22k/10k: 5.54 V -> 1.73 V, the 6.4 V flyback peak -> 2.0 V; 6.9 kohm source,
    # 10 nF: 69 us, fast enough for a 0.5 ms single-FET test pulse
    r = part("R_22k", ref="R23")
    r[1] += n.RELAY_COIL_LO
    r[2] += n.COIL_SENSE
    r = part("R_10k", ref="R24")
    r[1] += n.COIL_SENSE
    r[2] += n.GND
    c = part("C_10n", ref="C35")
    c[1] += n.COIL_SENSE
    c[2] += n.GND
