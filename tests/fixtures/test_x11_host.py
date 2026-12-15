#!/usr/bin/env python3
"""Virtual-display smoke test, executing a real generated native PRX."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
xvfb, exe, fixture = sys.argv[1:]
with tempfile.TemporaryDirectory(prefix='nm-x11-') as tmp:
    ms0 = Path(tmp)/'ms0'
    ms0.mkdir()
    argv = [exe, fixture, '--arg', 'fixture', '--ms0', str(ms0), '--slices', '100', '--batch', '4']
    # xvfb-run or its environment may redirect startup diagnostics. Preserve
    # both streams in execution order for the successful wrapped invocation.
    result = subprocess.run([xvfb, '-a', *argv], stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True, timeout=30)
    assert result.returncode == 0 and 'window_result=complete' in result.stdout and 'v0=15' in result.stdout, result.stdout
    env = dict(os.environ)
    env.pop('DISPLAY',None)
    no_display = subprocess.run(argv, env=env, capture_output=True,text=True,timeout=30)
    assert no_display.returncode == 2 and 'Cannot open X11 display' in no_display.stderr and '[startup] X11 window creation' in no_display.stderr, no_display
    assert 'window_progress reason=startup' in result.stdout and 'window_progress reason=exit' in result.stdout and 'window_threads guest_us=' in result.stdout, result
    assert 'frame_fnv64=' in result.stdout and 'keymap_queries=' in result.stdout, result
    assert '[startup] runtime initialization' in result.stdout and '[startup] initial framebuffer' in result.stdout, result
    missing_decoder = subprocess.run([*argv, '--media-modules'],capture_output=True,text=True,timeout=30)
    assert missing_decoder.returncode == 2 and '--media-modules requires --decoder' in missing_decoder.stderr, missing_decoder
    invalid = subprocess.run([*argv, '--batch', '0'],capture_output=True,text=True,timeout=30)
    assert invalid.returncode == 2, invalid
print('X11 host: real native PRX complete on virtual display; invalid batch and unavailable display rejected')
