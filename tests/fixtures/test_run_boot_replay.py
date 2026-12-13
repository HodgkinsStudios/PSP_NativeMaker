#!/usr/bin/env python3
"""Exercise the strict replay driver against the generated native PRX fixture."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

exe, fixture = sys.argv[1:3]
script = Path(__file__).resolve().parents[2] / 'tools/run_boot_replay.py'
base = [exe, fixture, '--arg', 'fixture', '--slices', '1', '--sample-slices', '1', '--control-stdin']
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    commands = root / 'commands.txt'
    def run(name, text):
        commands.write_text(text)
        out = root / name
        p = subprocess.run([sys.executable, str(script), '--commands', str(commands), '--output', str(out), '--', *base], capture_output=True, text=True, timeout=20)
        return p, out
    p, out = run('good', 'capture OLD/path/start.ppm\ninput 0x4000 128 128\nrun 100\nquit\n')
    assert p.returncode == 0, (p.stdout, p.stderr)
    r = json.loads((out/'report.json').read_text())
    assert r['full_transcript'] and r['acknowledged_commands'] == 3 and r['returncode'] == 0
    assert (out/'captures/start.ppm').is_file()
    p, out = run('error', 'run 0\ninput 0x4000 128 128\nquit\n')
    assert p.returncode == 1, (p.stdout, p.stderr)
    r = json.loads((out/'report.json').read_text())
    assert r['stopped_because'] == 'control_error' and r['delivered_commands'] == 1
    assert not r['full_transcript'] and 'control_input ' not in (out/'trace.log').read_text()
    p, out = run('early', 'run 100\ninput 0x4000 128 128\nquit\n')
    assert p.returncode == 1, (p.stdout, p.stderr)
    r = json.loads((out/'report.json').read_text())
    assert r['stopped_because'] == 'guest_complete' and not r['full_transcript']
    p, _ = run('duplicate', 'capture OLD/a.ppm\ncapture OTHER/a.ppm\nquit\n')
    assert p.returncode == 2 and 'duplicate capture' in p.stderr
    p, _ = run('trailing', 'quit\nrun 1\n')
    assert p.returncode == 2 and 'after quit' in p.stderr
print('Strict replay: completion, path remapping, command error, early terminal, invalid route passed')
