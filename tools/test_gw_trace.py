#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Parked switch-off regression: preserve observations, not inferred senders."""
from types import SimpleNamespace as NS
import unittest

from gw_trace import Trace


def frame(src, address, data):
    return NS(src=src, address=address, dat=bytes.fromhex(data))


class TraceTest(unittest.TestCase):
    def setUp(self):
        self.trace = Trace()

    def batch(self, ms, *frames):
        return self.trace.event(NS(which=lambda: 'can', logMonoTime=ms * 10**6, valid=True, can=frames))

    def test_switch_off(self):
        result = self.batch(0, frame(2, 0x5FF, '0000000001000000'),
                            frame(0, 0x2F9, '5dc4'), frame(2, 0x2F9, '5dc7'), frame(128, 0x2F9, '5dc7'))
        self.assertEqual(result['frames'][1:], [dict(src=0, id='2F9', data='5dc4'),
                                                dict(src=2, id='2F9', data='5dc7'),
                                                dict(src=128, id='2F9', data='5dc7')])
        after = self.batch(20, frame(130, 0x2F9, '5dc5'), frame(0, 0x2F9, '5dc5'))
        self.assertEqual([f['src'] for f in after['frames']], [130, 0])

    def test_independent_wrap_gap_and_batch_silence(self):
        self.batch(0, frame(1, 0x2B0, '000000000000f000'), frame(1, 0x1C3, '0000000000030000'))
        zero = '0000000000000000'
        row = self.batch(10, frame(1, 0x2B0, zero), frame(1, 0x1C3, zero))
        self.assertFalse(any(f['gap'] for f in row['frames']))
        self.assertEqual(self.batch(20)['frames'], [])
        row = self.batch(50, frame(1, 0x2B0, '0000000000002000'), frame(1, 0x1C3, '0000000000010000'))
        self.assertEqual(row['batch_dt_ns'], 30_000_000)
        self.assertEqual([f['gap'] for f in row['frames']], [True, False])
        self.assertEqual(row['frames'][0]['dt_ns'], 40_000_000)

    def restart_sample(self, ms, status, *, gas=False, brake=False, moving=False, control=True):
        frames = [frame(0, 0x239, ('05fa' if gas else '00ff') + '6320' + ('60' if brake else '40') + '003ff0'),
                  frame(0, 0x285, ('00780078' if moving else '00000000') + '00000000'),
                  frame(1, 0x28F, '0000440000' if control else '0000040000')]
        if status is not None:
            frames.append(frame(2, 0x30F, f'{status:02x}0000'))
        return self.batch(ms, *frames).get('stock_restart')

    def test_observed_stock_departures(self):
        for via, held in ((12, False), (28, True)):
            self.trace = Trace()
            self.restart_sample(0, 24, control=False)
            self.restart_sample(20, 24, gas=True, control=False)
            # In one stock departure 0x28F rose 11 ms before the first 12.
            self.restart_sample(29, None, gas=True, control=True)
            self.restart_sample(40, via, gas=True)
            self.restart_sample(60, 12, gas=held)
            self.restart_sample(100, 8, gas=held)
            event = self.restart_sample(180, 8, gas=held, moving=True)
            self.assertEqual(event['status_sequence'], [24, via, 12, 8] if via == 28 else [24, 12, 8])
            self.assertEqual(event['gas_at_motion'], held)
            self.assertEqual(event['gas_to_motion_ms'], 160)
            self.assertIsNone(self.restart_sample(200, 8, gas=held, moving=True))

    def test_no_departure_from_status_alone(self):
        for via, gas, brake, control, delay in [(40, True, False, True, 20), (12, False, False, True, 20),
                                                (12, True, True, True, 20), (12, True, False, False, 20),
                                                (12, True, False, True, 400)]:
            self.trace = Trace()
            self.restart_sample(0, 24, control=False)
            self.restart_sample(20, 24, gas=gas, control=False)
            self.restart_sample(40, via, gas=gas, brake=brake)
            self.restart_sample(60, 8, control=control)
            self.assertIsNone(self.restart_sample(60 + delay, 8, moving=True, control=control))

    def test_stock_restart_is_not_openpilot_engagement(self):
        # Stock has returned to 8, but the local hold guard is still latched.
        self.batch(0, frame(2, 0x30F, '080000'), frame(1, 0x2B0, '000000000000f000'))
        cs = NS(cruiseState=NS(enabled=False, available=True), canValid=True,
                standstill=False, gasPressed=True, brakePressed=False)
        row = self.trace.event(NS(which=lambda: 'carState', logMonoTime=1, valid=True, carState=cs))
        self.assertFalse(row['cruise_enabled'])
        self.assertTrue(row['gas_pressed'])
        cc = NS(longActive=False, cruiseControl=NS(cancel=False, resume=False))
        row = self.trace.event(NS(which=lambda: 'carControl', logMonoTime=2, valid=True, carControl=cc))
        self.assertFalse(row['long_active'] or row['cancel'] or row['resume'])
        tx = [frame(2, 0x239, '0000001000000000'), frame(2, 0x2B0, 'dc53a2ac1b007e03')]
        row = self.trace.event(NS(which=lambda: 'sendcan', logMonoTime=3, valid=True, sendcan=tx))
        self.assertEqual([f['id'] for f in row['frames']], ['239', '2B0'])
        # Queueing a command cannot advance the observed wire counter or clock.
        wire = self.batch(10, frame(1, 0x2B0, '0000000000000000'))
        self.assertFalse(wire['frames'][0]['gap'])
        self.assertEqual(wire['batch_dt_ns'], 10_000_000)


if __name__ == '__main__':
    unittest.main()
