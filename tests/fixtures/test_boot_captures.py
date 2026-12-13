#!/usr/bin/env python3
"""Exercise timestamped captures with the original synthetic AOT PRX."""
from pathlib import Path
import subprocess
import sys
import tempfile

exe, fixture = sys.argv[1:3]
base = [exe, fixture, '--arg', 'fixture', '--slices', '100']

def run(*args, ok=True):
    p = subprocess.run(base + list(args), capture_output=True, text=True)
    assert (p.returncode == 0) == ok, (p.returncode, p.stdout, p.stderr)
    return p.stdout + p.stderr

with tempfile.TemporaryDirectory() as td:
    root = Path(td)
    a, b, c, late = [root / name for name in ('a.ppm', 'b.ppm', 'c.ppm', 'late.ppm')]
    log = run('--sample-slices', '1', '--capture-at', f'1:{a}', '--capture-at', f'3:{b}', '--capture-at', f'1000:{late}', '--capture-ppm', str(c))
    assert 'timed_capture requested_us=1 actual_us=1' in log
    assert 'timed_capture requested_us=3 actual_us=6' in log
    assert 'timed_captures_requested=3 written=2' in log
    expected = b'P6\n480 272\n255\n' + bytes(480 * 272 * 3)
    assert a.read_bytes() == b.read_bytes() == c.read_bytes() == expected
    assert not late.exists()
    assert 'already exists' in run('--capture-ppm', str(a), ok=False)
    assert a.read_bytes() == expected
    assert 'strictly increasing' in run('--sample-slices', '1', '--capture-at', f'2:{late}', '--capture-at', f'1:{root / "unused"}', ok=False)
    assert 'Duplicate capture path' in run('--sample-slices', '1', '--capture-at', f'1:{late}', '--capture-ppm', str(late), ok=False)
    assert 'require --sample-slices' in run('--capture-at', f'1:{late}', ok=False)
    symlink = root / 'link.ppm'
    symlink.symlink_to(root / 'missing')
    assert 'already exists' in run('--capture-ppm', str(symlink), ok=False)
    assert not (root / 'missing').exists()
print('Timestamped captures, observation boundaries, incomplete events, and output exclusivity passed')
