#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stephen Bouche. See LICENSE and ATTRIBUTION.md.
"""Supplier drawing for the leaf-gw board-to-box cable (ORDER.md, "The board-to-box cable").

Writes drawing.svg next to this file. Render: rsvg-convert -w 1600 drawing.svg -o drawing.png
"""
import os

EMPTY = {9, 11}                       # no terminal, no wire, both ends
PAIRS = [(4, 6), (16, 18), (8, 7)]    # twisted: the CAN pairs
SETS, LENGTH_CM, AWG = 5, 15, 24
assert all(a not in EMPTY and b not in EMPTY for a, b in PAIRS)

W, H = 1600, 1180
o = []
def t(x, y, s, size=26, anchor="start", weight="normal", fill="#111"):
    s = s.replace("&", "&amp;").replace("<", "&lt;")
    o.append(f'<text x="{x}" y="{y}" font-family="DejaVu Sans, Arial" font-size="{size}" '
             f'text-anchor="{anchor}" font-weight="{weight}" fill="{fill}">{s}</text>')

def connector(cx, cy, title):
    """Wire side, latch up: odd cavities bottom row, even top; cavity 1 bottom-right."""
    cw, ch, gap = 58, 58, 8
    w = 9 * (cw + gap) + gap
    x0, y0 = cx - w / 2, cy
    o.append(f'<rect x="{x0}" y="{y0}" width="{w}" height="{2*ch+3*gap}" rx="10" fill="#cfe3f5" stroke="#246" stroke-width="3"/>')
    o.append(f'<rect x="{cx-70}" y="{y0-22}" width="140" height="22" rx="4" fill="#9cc3e6" stroke="#246" stroke-width="2"/>')
    t(cx, y0 - 30, "latch", 20, "middle", fill="#246")
    for i in range(9):
        col_x = x0 + gap + (8 - i) * (cw + gap)          # right to left
        for row, n in ((0, 2 * i + 2), (1, 2 * i + 1)):   # top even, bottom odd
            y = y0 + gap + row * (ch + gap)
            empty = n in EMPTY
            o.append(f'<rect x="{col_x}" y="{y}" width="{cw}" height="{ch}" rx="5" '
                     f'fill="{"#ffd6d6" if empty else "#fff"}" stroke="{"#c00" if empty else "#246"}" stroke-width="{3 if empty else 1.5}"/>')
            t(col_x + cw / 2, y + ch / 2 + 9, str(n), 24, "middle", "bold", "#c00" if empty else "#111")
            if empty:
                o.append(f'<line x1="{col_x+6}" y1="{y+6}" x2="{col_x+cw-6}" y2="{y+ch-6}" stroke="#c00" stroke-width="3"/>')
    t(cx, y0 + 2 * ch + 3 * gap + 36, title, 24, "middle", "bold")

o.append(f'<rect width="{W}" height="{H}" fill="#fff"/>')
t(W / 2, 70, f"{SETS} sets  -  leaf-gw board-to-box cable", 52, "middle", "bold", "#c00")
t(W / 2, 120, "2 x Molex 501646-1800 (iGrid, 18 circuits) per cable, crimps Molex 501647-1000", 28, "middle")
connector(410, 210, "END A - view from the WIRE side, latch up")
connector(1190, 210, "END B - view from the WIRE side, latch up")
o.append(f'<line x1="720" y1="275" x2="880" y2="275" stroke="#111" stroke-width="4" marker-end="url(#a)"/>')
o.insert(0, '<defs><marker id="a" markerWidth="12" markerHeight="12" refX="10" refY="6" orient="auto">'
            '<path d="M0,0 L12,6 L0,12 z" fill="#111"/></marker></defs>')
t(800, 245, f"{LENGTH_CM} cm", 26, "middle", "bold")

y = 470
t(80, y, f"Wire: UL1007 stranded, {AWG} or 26 AWG, insulation OD 0.95-1.50 mm (Molex limit), {LENGTH_CM} cm housing to housing.", 26)
y += 50
t(80, y, "Pin n to pin n: 1-1, 2-2, 3-3 ... 18-18 (straight through, same view at both ends).", 28, weight="bold")
y += 60
t(80, y, "POSITIONS 9 AND 11: EMPTY AT BOTH ENDS. NO TERMINAL, NO WIRE.", 34, weight="bold", fill="#c00")
y += 40
t(80, y, "16 wires per cable. Do not fill 9 or 11 even with an unconnected terminal.", 26, fill="#c00")
y += 40
t(80, y, "Both ends are the same, so the finished cable can be used either way round.", 26)
y += 70
t(80, y, "Twisted pairs (about 1 twist per 2 cm):  " + "  |  ".join(f"pin {a} with pin {b}" for a, b in PAIRS), 28, weight="bold")
y += 45
t(80, y, "Other 10 wires straight. No bundling or tape within 35 mm of either housing.", 26)
y += 80
t(80, y, "100% test, every cable:", 30, weight="bold")
for line in ["1. every pin n at end A has continuity to pin n at end B, for all 16 wired pins;",
             "2. no continuity between any two different pins;",
             "3. positions 9 and 11 are empty and open at both ends.",
             "Count by the circuit numbers molded on the housing (1, 2, 17, 18 and the circuit-1 mark).",
             "The map above shows the layout: odd row 1 3 5 ... 17, even row 2 4 6 ... 18."]:
    y += 44
    t(110, y, line, 26)
y += 80
t(80, y, "Wired pins: " + ", ".join(str(n) for n in range(1, 19) if n not in EMPTY), 24, fill="#444")
o.append("</svg>")
svg = f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}">' + "".join(o)
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "drawing.svg")
open(out, "w").write(svg)
print("wrote", out)
