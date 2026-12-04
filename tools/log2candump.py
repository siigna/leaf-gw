#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stephen Bouche. See LICENSE and ATTRIBUTION.md.
"""openpilot qlog / rlog -> candump lines, for leaf_iccan_check.py.

Reads the CAN frames the comma's panda logged (the `can` events; `sendcan`
too with --sendcan) and prints one line per frame:

    (1016.597230) can1 2B0#28679DAC5B004E06

`canN` is the panda bus: on comma's Nissan A harness, bus 1 is Chassis CAN as
the car receives it. Sent frames print as `txN`. The timestamp is the log's
monotonic time in seconds.

qlogs keep only about one CAN batch in 20 s, enough for the validator's
checksum and inverse-copy checks but not its smoothness check; rlogs keep all.

Needs pycapnp and zstandard (`nix develop .#openpilot`) and the cereal schema
from an openpilot checkout plus opendbc's car.capnp, which log.capnp imports:

    tools/log2candump.py --cereal ~/src/github/commaai/openpilot/openpilot/cereal \\
        --opendbc-car ~/src/github/commaai/opendbc/opendbc/car --bus 1 qlog-*.zst \\
        | tools/leaf_iccan_check.py

Files are read in the order given; pass segments in order. Read-only: it
never touches a bus.
"""
import argparse
import bz2
import io
import sys


def load_schema(cereal, opendbc_car):
    import capnp
    capnp.remove_import_hook()
    return capnp.load(f"{cereal}/log.capnp", imports=[cereal, opendbc_car])


def read_raw(path):
    data = open(path, "rb").read()
    if data[:4] == b"\x28\xb5\x2f\xfd":          # zstd frame magic
        import zstandard
        return zstandard.ZstdDecompressor().stream_reader(io.BytesIO(data)).read()
    if data[:3] == b"BZh":                       # older logs
        return bz2.decompress(data)
    return data


def lines(log, raw, bus=None, sendcan=False):
    services = ("can", "sendcan") if sendcan else ("can",)
    for ev in log.Event.read_multiple_bytes(raw):
        w = ev.which()
        if w not in services:
            continue
        tag = "can" if w == "can" else "tx"
        t = ev.logMonoTime / 1e9
        for f in getattr(ev, w):
            if bus is not None and f.src != bus:
                continue
            cid = f"{f.address:03X}" if f.address <= 0x7FF else f"{f.address:08X}"
            yield f"({t:.6f}) {tag}{f.src} {cid}#{bytes(f.dat).hex().upper()}"


def self_test(log):
    # Build a two-event log in memory and convert it: buses, ids, data, filter.
    ev1 = log.Event.new_message(logMonoTime=1_500_000_000, valid=True)
    c = ev1.init("can", 2)
    c[0].address, c[0].src, c[0].dat = 0x2B0, 1, bytes.fromhex("28679DAC5B004E06")
    c[1].address, c[1].src, c[1].dat = 0x18DAF110, 0, b"\x01\x02"
    ev2 = log.Event.new_message(logMonoTime=1_520_000_000, valid=True)
    s = ev2.init("sendcan", 1)
    s[0].address, s[0].src, s[0].dat = 0x1C3, 2, bytes.fromhex("000000006400FF27")
    raw = ev1.to_bytes() + ev2.to_bytes()
    got = list(lines(log, raw, sendcan=True))
    assert got == ["(1.500000) can1 2B0#28679DAC5B004E06",
                   "(1.500000) can0 18DAF110#0102",
                   "(1.520000) tx2 1C3#000000006400FF27"], got
    assert list(lines(log, raw, bus=1)) == ["(1.500000) can1 2B0#28679DAC5B004E06"]
    assert list(lines(log, raw)) == got[:2], "sendcan only with --sendcan"
    print("self-test OK")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--cereal", required=True, help="openpilot's cereal/ dir (log.capnp)")
    ap.add_argument("--opendbc-car", required=True, help="opendbc/car/ dir (car.capnp)")
    ap.add_argument("--bus", type=int, help="only this panda bus")
    ap.add_argument("--sendcan", action="store_true", help="also print sent frames as txN")
    ap.add_argument("--self-test", action="store_true")
    ap.add_argument("logs", nargs="*")
    a = ap.parse_args()
    log = load_schema(a.cereal, a.opendbc_car)
    if a.self_test:
        return self_test(log)
    for path in a.logs:
        for line in lines(log, read_raw(path), a.bus, a.sendcan):
            print(line)
    return 0


if __name__ == "__main__":
    sys.exit(main())
