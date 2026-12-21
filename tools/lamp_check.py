#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare independent optical samples with a bench demand trace. No bus access."""
import argparse
import csv
import itertools
import json
import sys
from collections import Counter


LAMPS = ('left', 'right', 'centre')
SOURCES = ('pedal', 'e55', 'e71')
FIELDS = ('t_ms', 'expected', *SOURCES, 'can_lamp', *LAMPS)


def samples(stream, max_gap):
    reader = csv.reader(stream, strict=True)
    if next(reader, []) != list(FIELDS):
        raise ValueError('expected header: ' + ','.join(FIELDS))
    previous = None
    for fields in reader:
        if len(fields) != len(FIELDS) or any(v not in ('0', '1') for v in fields[1:]):
            raise ValueError(f'line {reader.line_num}: expected a timestamp and eight binary channels')
        t = int(fields[0])
        if t < 0 or (previous is not None and not 0 < t - previous <= max_gap):
            raise ValueError(f'line {reader.line_num}: invalid time or gap at {t} ms')
        previous = t
        yield dict(zip(FIELDS, map(int, fields)))


def check(stream, *, max_gap, onset, release):
    if max_gap <= 0 or min(onset, release) < 0:
        raise ValueError('sample gap must be positive and delay limits nonnegative')
    result = {'failures': [], 'source_samples': Counter(), 'can_mismatch_samples': 0,
              'longest_dark_span_ms': dict.fromkeys(LAMPS, 0), 'longest_lit_span_ms': dict.fromkeys(LAMPS, 0),
              'onset_ms': {lamp: [] for lamp in LAMPS}, 'release_ms': {lamp: [] for lamp in LAMPS}}
    periods = 0
    # Only a change in the independent expectation starts a timing allowance.
    # A change of relay during continued demand must not hide a dropout.
    for expected, group in itertools.groupby(samples(stream, max_gap), key=lambda row: row['expected']):
        rows = list(group)
        start = rows[0]['t_ms']
        if not periods and expected:
            raise ValueError('start with an idle reference sample')
        for row in rows:
            source = '+'.join(s for s in SOURCES if row[s]) or 'none'
            result['source_samples'][source] += 1
            result['can_mismatch_samples'] += row['can_lamp'] != expected
        for lamp in LAMPS:
            span = result['longest_dark_span_ms' if expected else 'longest_lit_span_ms']
            matched = False
            for value, run in itertools.groupby(rows, key=lambda r: r[lamp]):
                first = next(run)['t_ms']
                if value != expected:
                    last = max((r['t_ms'] for r in run), default=first)
                    span[lamp] = max(span[lamp], last - first)
                    # Even a one-sample interruption matters after first match.
                    if matched:
                        result['failures'].append(f'{lamp} changed to {value} at {first} ms while expecting {expected}')
                elif not matched:
                    matched = True
                    delay = first - start
                    if periods:
                        result['onset_ms' if expected else 'release_ms'][lamp].append(delay)
                    limit = (onset if expected else release) if periods else 0
                    if delay > limit:
                        result['failures'].append(f'{lamp} took {delay} ms to reach {expected} at {start} ms (limit {limit} ms)')
            if not matched:
                result['failures'].append(f'{lamp} never reached {expected} in period starting at {start} ms')
        periods += 1
    if periods < 3 or periods % 2 == 0:
        raise ValueError('need at least one complete idle → demand → idle cycle')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=argparse.FileType('r'))
    parser.add_argument('--max-gap-ms', type=int, required=True)
    parser.add_argument('--onset-ms', type=int, required=True)
    parser.add_argument('--release-ms', type=int, required=True)
    args = parser.parse_args()
    try:
        report = check(args.capture, max_gap=args.max_gap_ms, onset=args.onset_ms, release=args.release_ms)
    except (ValueError, csv.Error, OSError) as error:
        parser.error(str(error))
    print(json.dumps(report, indent=2))
    return 1 if report['failures'] else 0


if __name__ == '__main__':
    sys.exit(main())
