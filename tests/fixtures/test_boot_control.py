#!/usr/bin/env python3
"""Verify live host control against original generated native code."""
from pathlib import Path
import subprocess
import sys
import tempfile

exe, fixture = sys.argv[1:3]
base = [exe, fixture, '--arg', 'fixture', '--slices', '1', '--sample-slices', '1', '--control-stdin']

def run(commands, *args):
    p = subprocess.run(base + list(args), input=commands, capture_output=True, text=True, timeout=20)
    assert p.returncode == 0, (p.returncode, p.stdout, p.stderr)
    return p.stdout

with tempfile.TemporaryDirectory() as td:
    root = Path(td)
    a, b = root / 'paused.ppm', root / 'resumed.ppm'
    log = run(f'capture {a}\ninput 0x4000 42 200\ninput 0xffffffff 0 0\nrun 0\nrun 1\ninput 0 128 128\nrun 100\ncapture {b}\ncapture {a}\nrun 1\nquit\n')
    assert 'control_ready guest_us=1 result=budget observations=1' in log, log
    assert 'control_input guest_us=1 buttons=0x00004000 x=42 y=200' in log
    assert 'control_error Invalid controller replay event' in log
    assert 'control_error Invalid control slice count' in log
    assert 'control_ready guest_us=2 result=budget observations=2' in log
    assert 'control_input guest_us=2 buttons=0x00000000 x=128 y=128' in log
    assert 'result=complete' in log and 'v0=0x0000000F' in log
    assert 'control_error Capture output already exists' in log
    assert 'control_error Guest is no longer runnable' in log
    expected = b'P6\n480 272\n255\n' + bytes(480 * 272 * 3)
    assert a.read_bytes() == b.read_bytes() == expected
    replay = root / 'input.txt'
    replay.write_text('3 0x4000 128 128\n')
    log = run('input 0 128 128\nrun 100\nquit\n', '--input-script', str(replay))
    assert 'control_error Scheduled replay still pending' in log
    assert 'replay_requested=1 replay_applied=1' in log
    log = run('threads\nprofile\nrun 100\nquit\n', '--profile-ge')
    assert 'thread_snapshot guest_us=1 count=1' in log and 'state=ready' in log
    assert 'ge_profile_total calls=0 failures=0 backend_host_ns=0 scheduler_host_ns=' in log
    log = run('services\nregs 9999\npeek32 0x1\nrun 100\nquit\n', '--trace-services')
    assert 'service_snapshot guest_us=1' in log and 'dropped=0' in log
    assert 'control_error Unknown thread' in log and 'control_error Invalid aligned guest address' in log
    assert 'result=complete' in log and 'v0=0x0000000F' in log
    log = run('services\nrun 100\nquit\n')
    assert 'control_error Service tracing is disabled' in log and 'service_snapshot' not in log
    p = subprocess.run(base, input='x'*4097+'\n', text=True, capture_output=True, timeout=20)
    assert p.returncode == 2 and 'oversized control line' in p.stderr
print('Native interactive pause, resume, capture, input validation and terminal lifecycle passed')
