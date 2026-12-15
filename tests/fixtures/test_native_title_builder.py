#!/usr/bin/env python3
"""End-to-end generic title builder using a real relocated, asset-free PRX."""
import hashlib
import fcntl
import os
import json
from pathlib import Path
import subprocess
import sys
import tempfile

builder, build, fixture, compiler = sys.argv[1:5]
build = Path(build).resolve()


def call(args, **kwargs):
    return subprocess.run([str(x) for x in args], capture_output=True, text=True, timeout=120, **kwargs)


with tempfile.TemporaryDirectory(prefix='nm-title-build-') as tmp:
    root = Path(tmp)
    output = root/'profile'
    base = [sys.executable,builder,fixture,'--build-dir',build,'--output',output,
            '--aot-cxx',compiler,'--host-cxx',compiler,'--module-id','relocated_profile',
            '--load-base','0x0a004000','--entry-stack','0x4000','--entry-priority','24']
    missing_output=root/'missing-profile'
    missing_fixture=build/'prx_importer'/'module.prx'
    missing = call([sys.executable,builder,missing_fixture,'--build-dir',build,'--output',missing_output,'--aot-cxx',compiler,'--host-cxx',compiler])
    assert missing.returncode!=0 and not (missing_output/'native_title').exists(), missing
    assert '2 missing' in (missing_output/'import_audit.log').read_text()
    bad = call(base+['--ram-mib','32'])
    assert bad.returncode and not output.exists(), bad
    malformed=call(base+['--ram-mib','64','--aot-unit-opt','../generated_unit_0000:1'])
    assert malformed.returncode and not output.exists(), malformed
    duplicate=call(base+['--ram-mib','64','--aot-unit-opt','generated_unit_0000:1','--aot-unit-opt','generated_unit_0000:2'])
    assert duplicate.returncode and not output.exists(), duplicate
    for span in ('0','0x20000','0x30000'):
        invalid=call(base+['--ram-mib','64','--logical-span',span])
        assert invalid.returncode and not output.exists(), invalid
    built = call(base+['--ram-mib','64','--aot-unit-opt','generated_unit_0000:1'])
    assert built.returncode == 0, (built.stdout,built.stderr)
    exe = output/'native_title'
    manifest = json.loads((output/'build_manifest.json').read_text())
    assert manifest['ram_mib']==64 and manifest['load_base']=='0xa004000' and manifest['entry_priority']==24
    assert manifest['aot_optimization']=='-O0' and manifest['aot_unit_optimizations']=={'generated_unit_0000':'-O1','generated_registry':'-O0'},manifest
    assert manifest['import_audit_exit']==0 and not manifest['diagnostic_build'], manifest
    assert hashlib.sha256(exe.read_bytes()).hexdigest()==manifest['artifacts_sha256']['native_title']
    assert hashlib.sha256(Path(fixture).read_bytes()).hexdigest()==manifest['source_image_sha256']
    assert not call(base+['--ram-mib','64']).returncode==0, 'must refuse an existing output'
    args=[exe,fixture,'--arg','fixture','--ram-mib','64','--entry-stack','0x4000','--entry-priority','24','--slices','1','--sample-slices','1','--control-stdin']
    result = call(args,input='threads\nrun 100\nquit\n')
    assert result.returncode==0 and 'result=complete' in result.stdout and 'v0=0x0000000F' in result.stdout, (result.stdout,result.stderr)
    assert 'entry=0x0A004000 priority=24' in result.stdout, result.stdout
    wrong=call([exe,fixture,'--ram-mib','32','--slices','100'])
    assert wrong.returncode==2, wrong
    for flag,value in [('--ram-mib','64x'),('--entry-stack','0x100000000'),('--entry-stack','511'),('--entry-priority','120'),('--entry-priority','-1')]:
        invalid=call([exe,fixture,flag,value])
        assert invalid.returncode==2 and 'boot probe:' in invalid.stderr, invalid
    runner = Path(builder).with_name('run_native_title.py')
    session = root/'session'
    command = [sys.executable,runner,output,fixture,'--session',session,'--arg','fixture','--slices','100','--sample-slices','1']
    mismatch = root/'wrong.prx'; mismatch.write_bytes(Path(fixture).read_bytes()+b'x')
    rejected = call([sys.executable,runner,output,mismatch,'--session',session])
    assert rejected.returncode==2 and not session.exists(), rejected
    rejected = call(command+['--allow-missing'])
    assert rejected.returncode and not session.exists(), rejected
    rejected = call(command+['--gl-batch'])
    assert rejected.returncode==2 and not session.exists(), rejected
    rejected = call(command+['--gl-resident'])
    assert rejected.returncode==2 and not session.exists(), rejected
    rejected = call(command+['--gl-multistate'])
    assert rejected.returncode==2 and not session.exists(), rejected
    launched = call(command)
    assert launched.returncode==0 and 'v0=0x0000000F' in launched.stdout, launched
    assert 'v0=0x0000000F' in (session/'trace.log').read_text()
    assert (session/'final.ppm').is_file() and (session/'ms0').is_dir()
    saved=json.loads((session/'result.json').read_text())
    assert saved['experimental_early_depth'] is False and saved['experimental_gl_batch'] is False and saved['experimental_gl_resident'] is False and saved['experimental_gl_multistate'] is False
    depth=call([sys.executable,runner,output,fixture,'--session',root/'depth','--arg','fixture','--slices','100','--sample-slices','1','--early-depth'])
    assert depth.returncode==0 and 'v0=0x0000000F' in depth.stdout, depth
    assert json.loads((root/'depth'/'result.json').read_text())['experimental_early_depth'] is True
    assert saved['ram_mib']==64 and saved['entry_stack']==0x4000 and saved['entry_priority']==24
    assert call(command).returncode!=0, 'existing session must be rejected'
    assert saved['persistent_memory_stick'] is False and saved['memory_stick']==str(session/'ms0')
    stick=root/'persistent-ms0'; stick.mkdir(); marker=stick/'existing.bin'; marker.write_bytes(b'existing-save')
    def persistent(run, path=stick):
        return [sys.executable,runner,output,fixture,'--session',root/run,'--arg','fixture','--slices','100','--sample-slices','1','--ms0',path]
    for name in ('persist-first','persist-second'):
        result=call(persistent(name))
        assert result.returncode==0 and marker.read_bytes()==b'existing-save',result
        report=json.loads((root/name/'result.json').read_text())
        assert report['persistent_memory_stick'] is True and report['memory_stick']==str(stick)
        assert not (root/name/'ms0').exists()
    fd=os.open(stick,os.O_RDONLY|os.O_DIRECTORY)
    try:
        fcntl.flock(fd,fcntl.LOCK_EX|fcntl.LOCK_NB)
        result=call(persistent('locked'))
        assert result.returncode==2 and 'already in use' in result.stderr and not (root/'locked').exists(),result
    finally:
        os.close(fd)
    for invalid in (output,root,root/'absent',marker):
        result=call(persistent('bad-stick',invalid))
        assert result.returncode==2 and not (root/'bad-stick').exists(),result
    native_save=root/'native-save'; native_save.mkdir()
    for name in ('native-save-first','native-save-second'):
        result=call([*persistent(name),'--native-savedata-root',native_save])
        assert result.returncode==0,result
        assert json.loads((root/name/'result.json').read_text())['native_savedata_root']==str(native_save)
    fd=os.open(native_save,os.O_RDONLY|os.O_DIRECTORY)
    try:
        fcntl.flock(fd,fcntl.LOCK_EX|fcntl.LOCK_NB)
        result=call([*persistent('native-save-locked'),'--native-savedata-root',native_save])
        assert result.returncode==2 and 'native savedata root is already in use' in result.stderr and not (root/'native-save-locked').exists(),result
    finally:
        os.close(fd)
    for invalid in (stick,output,root,root/'absent',marker):
        result=call([*persistent('bad-save-root'),'--native-savedata-root',invalid])
        assert result.returncode==2 and not (root/'bad-save-root').exists(),result
    damaged=root/'damaged'; damaged.mkdir()
    (damaged/'native_title').write_bytes(exe.read_bytes()+b'x')
    (damaged/'build_manifest.json').write_text(json.dumps(manifest))
    denied = call([sys.executable,runner,damaged,fixture,'--session',root/'damaged-session'])
    assert denied.returncode==2 and 'native executable SHA-256 mismatch' in denied.stderr
    assert not (root/'damaged-session').exists()
    unknown=call([sys.executable,builder,fixture,'--build-dir',build,'--output',root/'unknown-unit','--aot-cxx',compiler,'--host-cxx',compiler,'--aot-unit-opt','generated_unit_9999:1'])
    assert unknown.returncode and 'nonexistent generated unit' in unknown.stderr and not (root/'unknown-unit'/'native_title').exists(),unknown
    range_output=root/'range-profile'
    range_args=[str(range_output) if x==output else x for x in base]
    ranged=call(range_args+['--ram-mib','64','--unit-span','0x8000','--logical-span','0x20000','--aot-address-opt','0x0a004000:0x0a00c000:1'])
    assert ranged.returncode==0,(ranged.stdout,ranged.stderr)
    range_manifest=json.loads((range_output/'build_manifest.json').read_text())
    assert range_manifest['logical_span']==0x20000 and range_manifest['unit_span']==0x8000 and range_manifest['aot_unit_optimizations']=={'generated_unit_0000':'-O1','generated_registry':'-O0'},range_manifest
    assert range_manifest['aot_address_optimizations']==[{'start':'0xa004000','end':'0xa00c000','level':'-O1'}],range_manifest
    ranged_run=call([range_output/'native_title',fixture,'--arg','fixture','--ram-mib','64','--entry-stack','0x4000','--entry-priority','24','--slices','100'])
    assert ranged_run.returncode==0 and 'v0=0x0000000F' in ranged_run.stdout,ranged_run
    # Generator rejects truncated / overflowing numeric parameters.
    for n in ['0x100000000','0x08804000junk','-1']:
        invalid=call([build/'psp_recomp',fixture,'--auto',root/'bad',n,'0x20000','bad'])
        assert invalid.returncode!=0 and not (root/'bad').exists(), invalid
print('Generic title builder: strict import audit, 64 MiB relocation, custom native stack/priority, provenance, profile rejection, executable identity passed')
