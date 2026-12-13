#!/usr/bin/env python3
"""Compare numeric boot-probe evidence without requiring commercial images.

A prefix match is not a completed replay. Host timings are descriptive only;
identical observations and captures do not establish hardware parity.
"""
import argparse
import json
from pathlib import Path
import re
import sys

OBS = re.compile(r'observation (\d+) guest_us=(\d+) vblanks=(\d+) nonblack_pixels=(\d+) pcm_frames=(\d+) pcm_nonzero_frames=(\d+) pcm_peak=(\d+) pcm_dropped=(\d+)')
CAP = re.compile(r'control_capture guest_us=(\d+) sha256=([0-9a-fA-F]{64})')
INPUT = re.compile(r'control_input guest_us=(\d+) buttons=(0x[0-9a-fA-F]+) x=(\d+) y=(\d+)')
PROFILE = re.compile(r'ge_profile_total calls=(\d+) failures=(\d+) backend_host_ns=(\d+) scheduler_host_ns=(\d+)')


def parse(path):
    out = {'observations': [], 'captures': [], 'inputs': [], 'profile': None, 'terminal': None}
    with path.open(encoding='utf-8') as stream:
        for line in stream:
            line = line.rstrip('\r\n')
            for prefix, pattern, key in [('observation ', OBS, 'observations'), ('control_capture ', CAP, 'captures'), ('control_input ', INPUT, 'inputs'), ('ge_profile_total ', PROFILE, 'profile')]:
                if not line.startswith(prefix):
                    continue
                m = pattern.fullmatch(line)
                if m is None:
                    raise ValueError(f'malformed {key} record')
                row = tuple(m.groups())
                if key == 'observations':
                    row = tuple(map(int, row))
                    if row[0] != len(out[key]) + 1 or (out[key] and row[1] < out[key][-1][1]):
                        raise ValueError('nonsequential observations or backwards guest time')
                elif key == 'captures':
                    row = (int(row[0]), row[1].lower())
                elif key == 'inputs':
                    row = (int(row[0]), int(row[1], 16), int(row[2]), int(row[3]))
                elif key == 'profile':
                    out[key] = dict(zip(('calls', 'failures', 'backend_host_ns', 'scheduler_host_ns'), map(int, row)))
                    break
                out[key].append(row)
                break
            if line.startswith('result='):
                if out['terminal'] is not None:
                    raise ValueError('multiple terminal results')
                out['terminal'] = line
    if not out['observations']:
        raise ValueError('no observation records')
    return out


def compare(a, b):
    out = {}
    for key in ('observations', 'captures', 'inputs'):
        x, y = a[key], b[key]
        common = 0
        for l, r in zip(x, y):
            if l != r:
                break
            common += 1
        out[key] = {'reference_count': len(x), 'candidate_count': len(y), 'identical_prefix': common, 'full_match': common == len(x) == len(y)}
        if common < min(len(x), len(y)):
            out[key]['first_difference'] = {'reference': x[common], 'candidate': y[common]}
    out['terminal_match'] = a['terminal'] is not None and a['terminal'] == b['terminal']
    out['reference_terminal'] = a['terminal']
    out['candidate_terminal'] = b['terminal']
    out['reference_last_profile'] = a['profile']
    out['candidate_last_profile'] = b['profile']
    out['full_record_match'] = out['terminal_match'] and all(out[key]['full_match'] for key in ('observations', 'captures', 'inputs'))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('reference', type=Path)
    ap.add_argument('candidate', type=Path)
    ap.add_argument('--require-full-match', action='store_true', help='fail unless all parsed records and terminal results match')
    ap.add_argument('--require-prefix', type=int, default=0, help='fail unless at least this many initial observations match')
    args = ap.parse_args()
    if args.require_prefix < 0:
        ap.error('negative required prefix')
    try:
        report = compare(parse(args.reference), parse(args.candidate))
    except (OSError, ValueError) as exc:
        print(f'Invalid replay log: {exc}', file=sys.stderr)
        return 2
    print(json.dumps(report, indent=2))
    return int((args.require_full_match and not report['full_record_match']) or report['observations']['identical_prefix'] < args.require_prefix)


if __name__ == '__main__':
    sys.exit(main())
