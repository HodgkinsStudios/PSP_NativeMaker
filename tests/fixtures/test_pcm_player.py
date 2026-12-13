#!/usr/bin/env python3
"""Exercise pipe ownership, WAV framing, backpressure and child failure."""
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path
import tempfile
exe = sys.argv[1]
with tempfile.TemporaryDirectory(prefix='nm-pcm-') as d:
    root = Path(d)
    sink = root/'sink.py'
    dest = root/'stream.wav'
    sink.write_text('#!'+sys.executable+' -S\nimport sys\nfrom pathlib import Path\nPath('+repr(str(dest))+').write_bytes(sys.stdin.buffer.read())\n')
    sink.chmod(0o700)
    # The synthetic sink must not load host-specific Python site hooks before reading its pipe.
    def run(path,mode,env=None):
        r = subprocess.run([exe,str(path),mode],capture_output=True,text=True,timeout=12,env=env)
        assert r.returncode==0,(r.stdout,r.stderr)
        print(r.stdout.strip())
        return r.stdout
    run(sink,'exact')
    data=dest.read_bytes()
    expected=struct.pack('<4sI4s4sIHHIIHH4sI',b'RIFF',0xffffffff,b'WAVE',b'fmt ',16,1,2,44100,176400,4,16,b'data',0xffffffff)
    expected+=b''.join(struct.pack('<hh',i+100,-i-200) for i in range(128))
    assert data==expected, 'stream header or exact PCM samples mismatch'
    sink.write_text('#!'+sys.executable+' -S\nimport time,sys\ntime.sleep(0.5)\nsys.stdin.buffer.read()\n')
    run(sink,'backpressure')
    sink.write_text('#!'+sys.executable+' -S\nimport time,sys\nfrom pathlib import Path\ntime.sleep(0.25)\nPath('+repr(str(dest))+').write_bytes(sys.stdin.buffer.read())\n')
    result=run(sink,'burst')
    frames=int(result.split('submitted=')[1].split()[0])
    assert frames%128==0 and dest.read_bytes()==expected[:44]+b''.join(struct.pack('<hh', i%32768, -(i%32768)-1) for i in range(frames)), 'queued PCM order or bytes mismatch'
    sink.write_text('#!'+sys.executable+' -S\nimport time,sys\ntime.sleep(0.25)\nsys.stdin.buffer.read(44)\nsys.exit(7)\n')
    run(sink,'queued-exit')
    sink.write_text('#!'+sys.executable+' -S\nimport time\ntime.sleep(10)\n')
    run(sink,'abort')
    # Exit successfully without consuming PCM, after the normal drain deadline.
    # A missed deadline must be reported as a sink failure, even on exit status zero.
    sink.write_text('#!'+sys.executable+' -S\nimport time\ntime.sleep(4)\n')
    run(sink,'drain-timeout')
    # Wait until the header is read before exiting; this avoids a launch race.
    sink.write_text('#!'+sys.executable+' -S\nimport sys\nsys.stdin.buffer.read(44)\nsys.exit(7)\n')
    run(sink,'early-exit')
    ffplay=shutil.which('ffplay')
    if ffplay:
        run(ffplay,'dummy',dict(os.environ,SDL_AUDIODRIVER='dummy'))
