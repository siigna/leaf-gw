#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
import io
import unittest

from lamp_check import check


HEADER = 't_ms,expected,pedal,e55,e71,can_lamp,left,right,centre\n'
# Demand persists across a source hand-off. CAN status lags the optical edges.
TRACE = '''0,0,0,0,0,0,0,0,0
10,1,0,1,0,0,0,0,0
20,1,0,1,0,0,1,1,1
30,1,0,1,1,1,1,1,1
40,1,0,0,1,1,1,1,1
50,0,0,0,0,1,1,1,1
60,0,0,0,0,1,0,0,0
70,0,0,0,0,0,0,0,0
'''


class LampCheck(unittest.TestCase):
    def run_trace(self, rows):
        return check(io.StringIO(HEADER + rows), max_gap=10, onset=10, release=10)

    def test_overlap_and_can_lag(self):
        result = self.run_trace(TRACE)
        self.assertEqual(result['failures'], [])
        self.assertEqual(result['onset_ms']['left'], [10])
        self.assertEqual(result['release_ms']['centre'], [10])

    def test_single_dark_lamp_during_handoff(self):
        result = self.run_trace(TRACE.replace('40,1,0,0,1,1,1,1,1', '40,1,0,0,1,1,1,0,1'))
        self.assertEqual(len(result['failures']), 1)
        self.assertIn('right', result['failures'][0])
        self.assertIn('40 ms', result['failures'][0])

    def test_unintended_light_after_release(self):
        rows = TRACE + '80,0,0,0,0,0,1,0,0\n90,0,0,0,0,0,1,0,0\n100,0,0,0,0,0,0,0,0\n'
        report = self.run_trace(rows)
        self.assertEqual(len(report['failures']), 1)
        self.assertIn('80 ms', report['failures'][0])
        self.assertEqual(report['longest_lit_span_ms']['left'], 10)

    def test_missed_short_demand(self):
        result = self.run_trace('0,0,0,0,0,0,0,0,0\n10,1,0,0,0,1,0,0,0\n20,0,0,0,0,0,0,0,0\n')
        self.assertEqual(len(result['failures']), 3)

    def test_stuck_and_late(self):
        rows = TRACE.replace('20,1,0,1,0,0,1,1,1', '20,1,0,1,0,0,1,1,0')
        rows = rows.replace('60,0,0,0,0,1,0,0,0', '60,0,0,0,0,1,1,0,0')
        rows = rows.replace('70,0,0,0,0,0,0,0,0', '70,0,0,0,0,0,1,0,0')
        result = self.run_trace(rows)
        self.assertEqual(result['onset_ms']['centre'], [20])
        self.assertEqual(len(result['failures']), 2)

    def test_invalid_evidence(self):
        for rows in ('', TRACE[:TRACE.index('50,')], TRACE.replace('40,', '30,'),
                     TRACE.replace('40,', '41,'), TRACE.replace('20,1,', '20,?,'), TRACE.splitlines()[0]):
            with self.subTest(rows=rows), self.assertRaises(ValueError):
                self.run_trace(rows)


if __name__ == '__main__':
    unittest.main()
