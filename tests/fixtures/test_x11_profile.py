#!/usr/bin/env python3
"""Optional X11 profile integration: real AOT builder, manifest and launcher."""
import hashlib
import json
from pathlib import Path
import subprocess
import shutil
import sys
import tempfile
builder, build, fixture, compiler, xvfb = sys.argv[1:]
runner = Path(builder).with_name('run_native_title.py')
def call(args, **kwargs):
    return subprocess.run([str(x) for x in args], capture_output=True,text=True,timeout=120,**kwargs)
with tempfile.TemporaryDirectory(prefix='nm-window-profile-') as temp:
    root=Path(temp);profile=root/'profile';session=root/'session'
    made=call([sys.executable,builder,fixture,'--build-dir',build,'--output',profile,'--aot-cxx',compiler,'--host-cxx',compiler,'--module-id','window_profile','--x11','--aot-opt','1'])
    assert made.returncode==0,(made.stdout,made.stderr)
    mf=json.loads((profile/'build_manifest.json').read_text())
    assert mf['aot_optimization']=='-O1'
    for name in ('native_title','native_title_window'):
        assert hashlib.sha256((profile/name).read_bytes()).hexdigest()==mf['artifacts_sha256'][name]
    cmd=[sys.executable,runner,profile,fixture,'--session',session,'--arg','fixture','--slices','100','--batch','4','--window']
    rejected=call([*cmd,'--interactive'])
    assert rejected.returncode!=0 and not session.exists(),rejected
    bad_batch=call([*cmd,'--gl-batch'])
    assert bad_batch.returncode==2 and not session.exists(),bad_batch
    bad_resident=call([*cmd,'--gl-resident'])
    assert bad_resident.returncode==2 and not session.exists(),bad_resident
    bad_multi=call([*cmd,'--gl-multistate'])
    assert bad_multi.returncode==2 and not session.exists(),bad_multi
    result=call([xvfb,'-a',*cmd])
    assert result.returncode==0 and 'window_result=complete' in result.stdout and 'v0=15' in result.stdout,(result.stdout,result.stderr)
    report=json.loads((session/'result.json').read_text())
    assert report['experimental_early_depth'] is False and report['experimental_gl_batch'] is False and report['experimental_gl_resident'] is False and report['experimental_gl_multistate'] is False
    assert report['frontend']=='x11' and report['native_executable_sha256']==mf['artifacts_sha256']['native_title_window']
    assert 'window_result=complete' in (session/'trace.log').read_text() and (session/'ms0').is_dir()
    assert report['persistent_memory_stick'] is False
    stick=root/'memory-stick'; stick.mkdir(); marker=stick/'retained.dat'; marker.write_bytes(b'prior data')
    savedata=root/'native-save'; savedata.mkdir()
    shared=call([xvfb,'-a',sys.executable,runner,profile,fixture,'--session',root/'persistent','--arg','fixture','--slices','100','--batch','4','--window','--ms0',stick,'--native-savedata-root',savedata])
    assert shared.returncode==0 and marker.read_bytes()==b'prior data',shared
    shared_report=json.loads((root/'persistent'/'result.json').read_text())
    assert shared_report['persistent_memory_stick'] is True and shared_report['memory_stick']==str(stick)
    assert not (root/'persistent'/'ms0').exists()
    assert shared_report['native_savedata_root']==str(savedata)
    depth=call([xvfb,'-a',sys.executable,runner,profile,fixture,'--session',root/'depth','--arg','fixture','--slices','100','--batch','4','--window','--early-depth'])
    assert depth.returncode==0 and 'early depth experimental' in depth.stdout and 'v0=15' in depth.stdout,depth
    assert json.loads((root/'depth'/'result.json').read_text())['experimental_early_depth'] is True
    bad_media=call([sys.executable,runner,profile,fixture,'--session',root/'no-decoder','--window','--media-modules'])
    assert bad_media.returncode==2 and not (root/'no-decoder').exists(),bad_media
    decoder=shutil.which('ffmpeg')
    if decoder:
        media=call([xvfb,'-a',sys.executable,runner,profile,fixture,'--session',root/'media','--arg','fixture','--slices','100','--batch','4','--window','--media-modules','--decoder',decoder])
        assert media.returncode==0 and 'media modules experimental' in media.stdout and 'v0=15' in media.stdout,media
        assert json.loads((root/'media'/'result.json').read_text())['experimental_media_modules'] is True
    with (profile/'native_title_window').open('ab') as f:f.write(b'x')
    rejected=call([sys.executable,runner,profile,fixture,'--session',root/'denied','--window'])
    assert rejected.returncode==2 and 'native executable SHA-256 mismatch' in rejected.stderr and not (root/'denied').exists(),rejected
print('X11 build and manifest launch: native module complete, optional executable hash checked and invalid controls rejected')
