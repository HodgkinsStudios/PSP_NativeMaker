#!/usr/bin/env python3
"""Synthetic replay-comparator tests (no commercial data)."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

script = Path(__file__).resolve().parents[2] / 'tools/compare_boot_replays.py'
base = 'observation 1 guest_us=4 vblanks=0 nonblack_pixels=0 pcm_frames=1 pcm_nonzero_frames=0 pcm_peak=0 pcm_dropped=0\n'
extra = base.replace('observation 1 guest_us=4', 'observation 2 guest_us=8')
cap = 'control_capture guest_us=8 sha256=' + 'f'*64 + '\n'
end = 'result=budget pc=0x08804000\n'
with tempfile.TemporaryDirectory() as tmp:
    a, b = Path(tmp) / 'a.log', Path(tmp) / 'b.log'
    a.write_text(base+extra+cap+end)
    def run(content, *args):
        b.write_text(content)
        p = subprocess.run([sys.executable, str(script), str(a), str(b), *args], text=True, capture_output=True, timeout=10)
        return p.returncode, json.loads(p.stdout) if p.stdout else None
    code, report = run(base+extra+cap+end, '--require-full-match')
    assert code == 0 and report['full_record_match']
    code, report = run(base, '--require-prefix', '1')
    assert code == 0 and report['observations']['identical_prefix'] == 1 and not report['full_record_match']
    code, report = run(base+extra+cap.replace('f'*64, 'a'*64)+end, '--require-full-match')
    assert code == 1 and report['captures']['identical_prefix'] == 0
    code, report = run(base+extra.replace('pcm_peak=0','pcm_peak=1')+cap+end, '--require-prefix', '2')
    assert code == 1 and report['observations']['identical_prefix'] == 1
    assert run(extra)[0] == 2
    assert run('observation broken\n')[0] == 2
print('Replay comparator: full, prefix, pixel digest mismatch, observation mismatch and malformed input tests passed.')
