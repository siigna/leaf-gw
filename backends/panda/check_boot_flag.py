#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stephen Bouche. See LICENSE and ATTRIBUTION.md.
"""Check that a panda/Ocelot app image reads the boot flag where the bootstub writes it.

Usage: check_boot_flag.py OBJDUMP IMAGE.elf...

The bootstub and every app share `enter_bootloader_mode`, which the ocelot linker
script places at 0x2001FFFC. RetroPilot's stock apps also define it in C
(`uint32_t enter_bootloader_mode;`). With GCC >= 10 (default -fno-common) that
definition becomes the app's own .bss copy, which the compiler reaches through a
section anchor: the symbol table still says 0x2001FFFC, but the code reads a
different word. The app's early() then never sees the bootstub's BOOT_NORMAL and
resets forever (found on our Ocelot, 2026-12-06). Building with -fcommon fixes it.

So this checks the code, not the symbol: early() (or the function it was inlined
into) must load the literal 0x2001fffc.
"""
import re
import subprocess
import sys

FLAG = "0x2001fffc"
FUNCS = ("early", "__initialize_hardware_early")


def functions(disasm, names):
    """Disassembly lines of the named functions."""
    out, cur = {}, None
    for line in disasm.splitlines():
        m = re.match(r"^[0-9a-f]+ <([^>]+)>:$", line)
        if m:
            cur = m.group(1) if m.group(1) in names else None
            if cur:
                out[cur] = []
        elif cur is not None:
            out[cur].append(line)
    return out


def check(objdump, elf):
    disasm = subprocess.run([objdump, "-d", elf], check=True, capture_output=True, text=True).stdout
    found = functions(disasm, FUNCS)
    if not found:
        return f"{elf}: no early() / __initialize_hardware_early() found"
    for name, lines in found.items():
        if any(re.search(r"\.word\s+" + FLAG + r"\b", l) for l in lines):
            return None
    return (f"{elf}: early() never loads {FLAG}; it reads its own copy of "
            "enter_bootloader_mode (build with -fcommon, or declare it extern)")


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    errors = [e for e in (check(argv[1], elf) for elf in argv[2:]) if e]
    for e in errors:
        print("FAIL:", e)
    if not errors:
        print(f"boot flag OK in {len(argv) - 2} image(s)")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
