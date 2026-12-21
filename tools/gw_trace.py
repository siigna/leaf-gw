#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Read-only parked trace. Emit JSON lines using cereal batch timestamps.

On the comma: python3 gw_trace.py --live --seconds 120 > trace.jsonl
Offline: python3 tools/gw_trace.py --cereal DIR --opendbc-car DIR rlog.zst
Use full rlogs, not decimated qlogs. Start a new process for each route.
"""
import argparse
import json
import time


SOURCES = {0x2B0: (1,), 0x1C3: (1,), 0x28F: (1,), 0x2F9: (0, 2, 128, 130),
           0x5FF: (2,), 0x30F: (2,), 0x239: (0,), 0x285: (0,), 0x35D: (0,)}
SERVICES = ('can', 'pandaStates', 'onroadEvents', 'carState', 'carControl', 'sendcan')


class StockRestart:
    """Annotate the two recorded accelerator-led departures, never infer consent to engage."""
    LENGTHS = {0x239: 8, 0x285: 8, 0x28F: 5, 0x30F: 3}

    NEXT = {24: (28, 12), 28: (12,), 12: (8,), 8: ()}

    def __init__(self):
        self.reset()

    def reset(self):
        self.latest = {}
        self.sequence = []
        self.gas_edge = None

    def update(self, t, batch):
        # Work in batch time: frame order within a batch cannot establish causality.
        if any(not 0 <= t - stamp < 200_000_000 for stamp, _ in self.latest.values()):
            self.reset()
        old_pedal = self.latest.get(0x239)
        for addr, data in batch:
            if addr not in self.LENGTHS:
                continue
            if len(data) != self.LENGTHS[addr]:
                self.reset()
                return None
            self.latest[addr] = t, data
            if addr == 0x239 and (data[4] & 0x20 or not (data[2] & 2) or data[3] & 0x1f):
                self.reset()
                return None
            if addr == 0x30F:
                status = data[0]
                if self.sequence and status == self.sequence[-1]:
                    continue
                if status == 24:
                    self.sequence = [24]
                    self.gas_edge = None
                elif self.sequence and status in self.NEXT[self.sequence[-1]]:
                    self.sequence.append(status)
                else:
                    self.sequence = []
                    self.gas_edge = None
        if not self.sequence or len(self.latest) != len(self.LENGTHS):
            return None
        gas = self.latest[0x239][1][0] > 3
        wheels = self.latest[0x285][1]
        control = bool(self.latest[0x28F][1][2] & 0x40)
        if self.gas_edge is not None and t - self.gas_edge > 2_000_000_000:
            self.gas_edge = None
        if self.sequence[-1] == 24:
            # The control flag can rise before 0x30F changes. Test it at the
            # pedal edge, not again while waiting for the next status frame.
            if any(wheels[:4]):
                self.gas_edge = None
            elif not control and gas and old_pedal and old_pedal[1][0] <= 3:
                self.gas_edge = t
        elif (self.sequence[-1] == 8 and self.gas_edge is not None and control
              and any(wheels[:2]) and any(wheels[2:4])):
            event = dict(status_sequence=self.sequence, gas_at_motion=gas,
                         gas_to_motion_ms=(t - self.gas_edge) / 1e6)
            self.reset()
            return event
        return None


class Trace:
    def __init__(self):
        self.last_batch = None
        self.previous = {}
        self.restart = StockRestart()

    def event(self, ev):
        kind = ev.which()
        if kind not in SERVICES:
            return None
        t = ev.logMonoTime
        row = dict(t_ns=t, service=kind, valid=ev.valid)
        if kind == 'pandaStates':
            # Includes harness orientation (not relay position), faults, uptime,
            # per-bus lost/error/reset counts and RX/TX buffer overflows.
            row['pandas'] = [p.to_dict() for p in ev.pandaStates]
        elif kind == 'onroadEvents':
            row['events'] = [str(e.name) for e in ev.onroadEvents]
        elif kind == 'carState':
            cs = ev.carState
            row.update(cruise_enabled=cs.cruiseState.enabled, available=cs.cruiseState.available,
                       can_valid=cs.canValid, standstill=cs.standstill,
                       gas_pressed=cs.gasPressed, brake_pressed=cs.brakePressed)
        elif kind == 'carControl':
            cc = ev.carControl
            row.update(long_active=cc.longActive, cancel=cc.cruiseControl.cancel, resume=cc.cruiseControl.resume)
        elif kind == 'sendcan':
            # Controller output is not evidence of delivery. Keep it out of the RX clock and counters.
            row['frames'] = [dict(src=f.src, id=f'{f.address:03X}', data=f.dat.hex()) for f in ev.sendcan
                             if f.src == 2 and f.address in (0x239, 0x2B0, 0x1C3)]
        else:
            row['batch_dt_ns'] = None if self.last_batch is None else t - self.last_batch
            if self.last_batch is not None and t < self.last_batch:
                self.previous.clear()
            self.last_batch = t
            row['frames'] = []  # Keep empty batches: no match differs from no batch.
            batch = []
            for f in ev.can:
                a = f.address
                if a not in SOURCES or f.src not in SOURCES[a]:
                    continue
                d = f.dat
                if a in StockRestart.LENGTHS:
                    batch.append((a, d))
                item = dict(src=f.src, id=f'{a:03X}', data=d.hex())
                row['frames'].append(item)
                if a not in (0x2B0, 0x1C3) or len(d) != 8:
                    continue
                counter, modulus = (d[6] >> 4, 16) if a == 0x2B0 else (d[5] & 3, 4)
                item['counter'] = counter
                if a in self.previous:
                    stamp, prev = self.previous[a]
                    item.update(dt_ns=t - stamp, gap=counter != (prev + 1) % modulus)
                self.previous[a] = t, counter
            if ev.valid:
                restart = self.restart.update(t, batch)
                if restart:
                    row['stock_restart'] = restart
            else:
                self.restart.reset()
        return row


def live(seconds):
    import openpilot.cereal.messaging as messaging
    poller = messaging.Poller()
    sockets = [messaging.sub_sock(name, poller=poller, conflate=False) for name in SERVICES]
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        for sock in poller.poll(100):
            yield from messaging.drain_sock(sock)


def replay(args):
    from log2candump import load_schema, read_raw
    log = load_schema(args.cereal, args.opendbc_car)
    for path in args.logs:
        yield from log.Event.read_multiple_bytes(read_raw(path))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--live', action='store_true')
    parser.add_argument('--seconds', type=int, default=120)
    parser.add_argument('--cereal')
    parser.add_argument('--opendbc-car')
    parser.add_argument('logs', nargs='*')
    args = parser.parse_args()
    if args.live:
        if args.logs or args.seconds <= 0:
            parser.error('--live needs positive seconds and no log files')
    elif not (args.logs and args.cereal and args.opendbc_car):
        parser.error('replay needs --cereal, --opendbc-car and one or more rlogs')
    trace = Trace()
    for event in live(args.seconds) if args.live else replay(args):
        row = trace.event(event)
        if row is not None:
            print(json.dumps(row, separators=(',', ':')), flush=True)


if __name__ == '__main__':
    main()
