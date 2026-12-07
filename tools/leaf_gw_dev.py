#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stephen Bouche. See LICENSE and ATTRIBUTION.md.
"""Talk to the leaf_gw_dev image (Ocelot, USB panda interface) on the bench.

    leaf_gw_dev.py status            version + decoded gateway status
    leaf_gw_dev.py watch [seconds]   status once a second
    leaf_gw_dev.py candump [seconds] received CAN frames from all three buses
    leaf_gw_dev.py bootloader        reboot into the ROM bootloader (for DFU reflashing)

Also works on RetroPilot's stock chimera for `bootloader` (same 0xd1 request).
Needs pyusb (nix-shell -p 'python3.withPackages(p: [p.pyusb])' -p libusb1).
Read-only: the dev image ignores anything the host sends on its CAN endpoint.
"""
import struct
import sys
import time

VID, PID = 0xBBAA, 0xDDCC
STATES = {0: "WAIT", 1: "ENGAGING", 2: "ENGAGED", 3: "FAULT", 4: "PROBING", 5: "PASSTHRU"}
BUS = {0: "CAN1 ADAS side", 1: "CAN2 car side", 2: "CAN3 V-CAN tap"}


def decode_status(b):
    """The 40-byte v1 layout from gw_panda.c (request 0xe5)."""
    if len(b) < 40 or b[0] != 1:
        raise ValueError(f"unexpected status ({len(b)} bytes, version {b[0] if b else None})")
    (_, st, fwd, sub, up, t_state, adas, car, fwd_errs, drops, fault, eng, brk, cmd, prs) = struct.unpack(
        "<BBBBIIIIIIHBBii", bytes(b[:40]))
    return {"state": STATES.get(st, f"?{st}"), "forwarding": bool(fwd), "substituting": bool(sub),
            "uptime_ms": up, "in_state_ms": (up - t_state) & 0xFFFFFFFF, "adas_rx": adas, "car_rx": car,
            "fwd_errs": fwd_errs, "usb_rx_drops": drops, "fault": fault, "op_engaged": bool(eng),
            "op_brake": bool(brk), "op_command": cmd, "op_pressure": prs}


def decode_frames(buf):
    """panda bulk EP1 records, 16 bytes each: RIR, RDTR (bus in bits 4..7), RDLR, RDHR."""
    for i in range(0, len(buf) - 15, 16):
        rir, rdtr, rdlr, rdhr = struct.unpack("<IIII", bytes(buf[i:i + 16]))
        ext = bool(rir & 4)
        addr = (rir >> 3) if ext else (rir >> 21)
        n = rdtr & 0xF
        data = struct.pack("<II", rdlr, rdhr)[:n]
        yield (rdtr >> 4) & 0xF, addr, ext, data


def self_test():
    st = struct.pack("<BBBBIIIIIIHBBii", 1, 2, 1, 1, 5000, 1000, 10, 20, 0, 0, 0, 1, 0, 2600, 0)
    d = decode_status(st)
    assert d["state"] == "ENGAGED" and d["in_state_ms"] == 4000 and d["op_command"] == 2600, d
    frame = struct.pack("<IIII", (0x2B0 << 21) | 0, (1 << 4) | 8, 0x04030201, 0x08070605)
    (bus, addr, ext, data), = list(decode_frames(frame))
    assert (bus, addr, ext, data) == (1, 0x2B0, False, bytes(range(1, 9))), (bus, addr, ext, data)
    try:
        decode_status(b"\x02" + b"\0" * 39)
        raise AssertionError("bad layout version accepted")
    except ValueError:
        pass
    print("self-test OK")


def dev():
    import usb.core
    d = usb.core.find(idVendor=VID, idProduct=PID)
    if d is None:
        sys.exit("no leaf_gw_dev / panda on USB")
    return d


def main(argv):
    cmd = argv[1] if len(argv) > 1 else "status"
    if cmd == "--self-test":
        return self_test()
    d = dev()
    if cmd == "bootloader":
        try:
            d.ctrl_transfer(0x40, 0xD1, 0, 0, b"", timeout=500)
        except Exception:
            pass   # it resets mid-transfer
        print("sent: enter ROM bootloader")
        return
    ver = bytes(d.ctrl_transfer(0xC0, 0xD6, 0, 0, 64, timeout=500)).split(b"\0")[0].decode("ascii", "replace")
    print("version:", ver)
    if cmd in ("status", "watch"):
        n = int(argv[2]) if cmd == "watch" and len(argv) > 2 else 1
        for i in range(n):
            s = decode_status(d.ctrl_transfer(0xC0, 0xE5, 0, 0, 64, timeout=500))
            print(" ".join(f"{k}={v}" for k, v in s.items()))
            if i + 1 < n:
                time.sleep(1)
    elif cmd == "candump":
        end = time.time() + (float(argv[2]) if len(argv) > 2 else 10)
        while time.time() < end:
            try:
                buf = d.read(0x81, 0x40, timeout=200)
            except Exception:
                continue
            for bus, addr, ext, data in decode_frames(buf):
                print(f"({time.time():.6f}) can{bus} {addr:0{8 if ext else 3}X}#{data.hex().upper()}")
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv)
