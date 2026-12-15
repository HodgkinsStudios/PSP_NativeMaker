#!/usr/bin/env python3
"""Launch an experimental native title build using its recorded profile.

Game bytes remain in owner-selected paths. Each run gets a new private log and
writable memory stick by default; an explicit persistent directory is optional.
Runtime arguments are taken from the checked manifest.
"""
import argparse
import fcntl
import os
from contextlib import ExitStack
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

SOURCE = Path(__file__).resolve().parent.parent


def digest(path):
    h = hashlib.sha256()
    with path.open('rb') as f:
        for block in iter(lambda: f.read(1024*1024), b''):
            h.update(block)
    return h.hexdigest()


def inside(path, root):
    return path == root or root in path.parents


def expected_sha(value):
    if not isinstance(value, str) or not re.fullmatch(r'[0-9a-f]{64}', value):
        raise ValueError('invalid SHA-256 in build manifest')
    return value


def integer(value, lo, hi, alignment=1):
    if type(value) is not int or not lo <= value <= hi or value % alignment:
        raise ValueError('invalid integer in build manifest')
    return value


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('profile', type=Path, help='Private build directory containing build_manifest.json')
    p.add_argument('image', type=Path, help='The original decrypted ELF/PRX used for the build')
    p.add_argument('--session', type=Path, required=True, help='Fresh private session directory')
    p.add_argument('--ms0', type=Path, help='Existing dedicated persistent memory stick directory (default: isolated session/ms0)')
    p.add_argument('--native-savedata-root', type=Path, help='Existing dedicated native-only save directory (opt-in; not PSP save format)')
    p.add_argument('--disc', type=Path, help='Optional original extracted disc tree, mounted read-only')
    p.add_argument('--local-adhoc', action='store_true', help='Isolated in-process PSP ad-hoc bus, no host networking')
    p.add_argument('--media-modules', action='store_true', help='Experimental decoder-backed firmware/media provider (requires --decoder)')
    p.add_argument('--texture-cache', action='store_true', help='Experimental exact-byte validated decoded texture cache, default off')
    p.add_argument('--gl-multistate', action='store_true', help='Experimental ordered multi-state tile groups; requires --gl-resident')
    p.add_argument('--gl-resident', action='store_true', help='Experimental event-local exact-target residency; requires --gl-batch')
    p.add_argument('--gl-batch', action='store_true', help='Experimental event-local compatible draw batching; requires --gl-compute')
    p.add_argument('--gl-canonical-ram-clut', action='store_true', help='Experimental validated RAM-only CLUT batching; requires --gl-canonical')
    p.add_argument('--gl-canonical-adaptive', action='store_true', help='Conservative cold canonical draw cost policy; requires --gl-canonical')
    p.add_argument('--gl-canonical', action='store_true', help='Experimental event-local canonical EDRAM draw groups; requires --gl-compute')
    p.add_argument('--gl-hardware', action='store_true', help='Experimental vertex/fragment rasterization with compute fallback; requires --gl-compute')
    p.add_argument('--gl-compute', action='store_true', help='Experimental Linux OpenGL compute pixel path; synchronous readback, default off')
    p.add_argument('--early-depth', action='store_true', help='Experimental software GE early depth rejection (default off)')
    p.add_argument('--decoder', type=Path, help='Optional FFmpeg executable')
    p.add_argument('--arg', default='disc0:/PSP_GAME/SYSDIR/EBOOT.BIN', help='Guest executable path argument')
    p.add_argument('--slices', type=int, help='Execution budget; window defaults to unlimited, diagnostic to 100000')
    p.add_argument('--window', action='store_true', help='Use optional X11 frontend built with --x11')
    p.add_argument('--audio-player', type=Path, help='Optional ffplay executable for experimental X11 audio')
    p.add_argument('--unpaced', action='store_true', help='Disable window guest-clock pacing')
    p.add_argument('--batch', type=int, default=256, help='Window execution batch size')
    p.add_argument('--sample-slices', type=int, default=4000)
    p.add_argument('--interactive', action='store_true')
    p.add_argument('--allow-missing', action='store_true', help='Explicit diagnostic only, actual missing calls fault')
    p.add_argument('--profile-ge', action='store_true')
    a = p.parse_args()
    if a.gl_multistate and not a.gl_resident: p.error('--gl-multistate requires --gl-resident')
    if a.gl_resident and not a.gl_batch: p.error('--gl-resident requires --gl-batch')
    if a.gl_canonical_ram_clut and not a.gl_canonical: p.error('--gl-canonical-ram-clut requires --gl-canonical')
    if a.gl_canonical_adaptive and not a.gl_canonical: p.error('--gl-canonical-adaptive requires --gl-canonical')
    if a.gl_canonical and not a.gl_compute: p.error('--gl-canonical requires --gl-compute')
    if a.gl_hardware and not a.gl_compute: p.error('--gl-hardware requires --gl-compute')
    if a.gl_batch and not a.gl_compute: p.error('--gl-batch requires --gl-compute')
    if a.slices is None: a.slices = 0 if a.window else 100000
    if a.window:
        if not 0 <= a.slices <= 10000000 or not 1 <= a.batch <= 10000 or a.interactive or a.profile_ge:
            p.error('invalid window options; diagnostic control/profiling are not supported in window mode')
    elif a.audio_player or a.unpaced or not 1 <= a.slices <= 10000000 or not 1 <= a.sample_slices <= 10000000 or 1+(a.slices-1)//a.sample_slices > 10000:
        p.error('invalid diagnostic slice or sample count')
    if len(a.arg.encode('utf-8'))>4095 or '\0' in a.arg:
        p.error('invalid guest argument')
    profile = a.profile.resolve(strict=True)
    image = a.image.resolve(strict=True)
    executable_name = 'native_title_window' if a.window else 'native_title'
    exe = (profile/executable_name).resolve(strict=True)
    session = a.session.resolve()
    disc = a.disc.resolve(strict=True) if a.disc else None
    decoder = a.decoder.resolve(strict=True) if a.decoder else None
    if not profile.is_dir() or exe.parent != profile or not image.is_file() or not exe.is_file():
        p.error('invalid profile or input executable')
    if session.exists() or inside(session,SOURCE) or inside(image,session) or inside(session,profile) or (disc and (not disc.is_dir() or inside(session,disc) or inside(disc,session))):
        p.error('session must be a new private directory outside source, profile and disc tree')
    persistent_ms0 = a.ms0.resolve(strict=True) if a.ms0 else None
    if persistent_ms0 is not None:
        protected = [SOURCE, profile, image, session] + ([disc] if disc else [])
        if not persistent_ms0.is_dir() or any(inside(persistent_ms0, x) or inside(x, persistent_ms0) for x in protected):
            p.error('persistent ms0 must be a dedicated directory disjoint from source, profile, input, session and disc')
    savedata = a.native_savedata_root.resolve(strict=True) if a.native_savedata_root else None
    if savedata is not None:
        protected = [SOURCE, profile, image, session] + ([disc] if disc else []) + ([persistent_ms0] if persistent_ms0 else [])
        if not savedata.is_dir() or any(inside(savedata, x) or inside(x, savedata) for x in protected):
            p.error('native savedata root must be a dedicated directory disjoint from source, profile, input, session and mounted media')
    player = a.audio_player.resolve(strict=True) if a.audio_player else None
    if player and not player.is_file():
        p.error('audio player must be an existing executable file')
    if a.media_modules and not decoder:
        p.error('--media-modules requires --decoder')
    if decoder and not decoder.is_file():
        p.error('decoder must be an existing executable file')
    mf = profile/'build_manifest.json'
    if mf.stat().st_size > 65536:
        p.error('oversized build manifest')
    m = json.loads(mf.read_text())
    if not isinstance(m, dict) or m.get('format') != 'psp-nativemaker-experimental-build-v1':
        raise ValueError('unsupported build manifest format')
    ram = integer(m.get('ram_mib'),32,64,32)
    stack = integer(m.get('entry_stack'),512,0x1000000,16)
    priority = integer(m.get('entry_priority'),8,119)
    if len(a.arg.encode('utf-8'))+1>stack-336:
        p.error('guest argument exceeds configured entry stack')
    if digest(image) != expected_sha(m.get('source_image_sha256')):
        raise ValueError('input executable SHA-256 mismatch')
    if digest(exe) != expected_sha(m['artifacts_sha256'][executable_name]):
        raise ValueError('native executable SHA-256 mismatch')
    if a.allow_missing and m.get('diagnostic_build') is not True:
        p.error('--allow-missing requires an explicitly diagnostic build')
    # Lock the directory itself rather than creating a guest-visible lock file.
    # Pass the descriptor through exec so a surviving native child still holds it.
    with ExitStack() as cleanup:
        lock_fds = ()
        for directory, label in ((persistent_ms0, 'persistent ms0'), (savedata, 'native savedata root')):
            if directory is None:
                continue
            lock_fd = os.open(directory, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
            cleanup.callback(os.close, lock_fd)
            try:
                fcntl.flock(lock_fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                p.error(f'{label} is already in use by another runner')
            lock_fds += (lock_fd,)
        session.mkdir(parents=True,exist_ok=False)
        ms0 = persistent_ms0 or session/'ms0'
        if persistent_ms0 is None:
            ms0.mkdir()
        argv = [str(exe),str(image),'--ram-mib',str(ram),'--entry-stack',str(stack),'--entry-priority',str(priority),
                '--ms0',str(ms0),'--arg',a.arg,'--slices',str(a.slices)]
        if a.window:
            argv += ['--batch',str(a.batch)]
            if a.unpaced: argv += ['--unpaced']
            if player: argv += ['--audio-player',str(player)]
        else:
            argv += ['--sample-slices',str(a.sample_slices),'--capture-ppm',str(session/'final.ppm')]
        if savedata: argv += ['--native-savedata-root',str(savedata)]
        if disc: argv += ['--disc',str(disc)]
        if decoder: argv += ['--decoder',str(decoder)]
        if a.media_modules: argv += ['--media-modules']
        if a.local_adhoc: argv += ['--local-adhoc']
        if a.early_depth: argv += ['--early-depth']
        if a.gl_compute: argv += ['--gl-compute']
        if a.gl_canonical: argv += ['--gl-canonical']
        if a.gl_canonical_adaptive: argv += ['--gl-canonical-adaptive']
        if a.gl_canonical_ram_clut: argv += ['--gl-canonical-ram-clut']
        if a.gl_hardware: argv += ['--gl-hardware']
        if a.gl_batch: argv += ['--gl-batch']
        if a.gl_resident: argv += ['--gl-resident']
        if a.gl_multistate: argv += ['--gl-multistate']
        if a.texture_cache: argv += ['--texture-cache']
        if a.interactive: argv += ['--control-stdin']
        if a.allow_missing: argv += ['--allow-missing']
        if a.profile_ge: argv += ['--profile-ge']
        print('Private session:',session,flush=True)
        print('Runtime profile:',ram,'MiB, stack',stack,'priority',priority,flush=True)
        # Line-buffer the probe on POSIX so the interactive ready prompt remains visible.
        proc = subprocess.Popen(['stdbuf','-oL',*argv],cwd=session,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,pass_fds=lock_fds)
        try:
            with (session/'trace.log').open('xb') as log:
                for line in proc.stdout:
                    log.write(line); log.flush()
                    sys.stdout.buffer.write(line); sys.stdout.buffer.flush()
            rc = proc.wait()
        finally:
            if proc.poll() is None:
                proc.terminate()
                try: proc.wait(timeout=5)
                except subprocess.TimeoutExpired: proc.kill(); proc.wait()
        (session/'result.json').write_text(json.dumps({'returncode':rc,'profile_sha256':digest(mf),
            'source_image_sha256':m['source_image_sha256'],'native_executable_sha256':m['artifacts_sha256'][executable_name],
            'memory_stick': str(ms0), 'persistent_memory_stick': persistent_ms0 is not None, 'native_savedata_root': str(savedata) if savedata else None,
            'ram_mib':ram,'entry_stack':stack,'entry_priority':priority,'diagnostic_missing':a.allow_missing,'frontend': 'x11' if a.window else 'diagnostic','audio_player': str(player) if player else None, 'experimental_media_modules':a.media_modules,'local_adhoc':a.local_adhoc, 'experimental_early_depth':a.early_depth,'experimental_gl_compute':a.gl_compute,'experimental_texture_cache':a.texture_cache,'experimental_gl_batch':a.gl_batch,'experimental_gl_resident':a.gl_resident,'experimental_gl_multistate':a.gl_multistate,'experimental_gl_hardware':a.gl_hardware,'experimental_gl_canonical':a.gl_canonical, 'experimental_gl_canonical_adaptive':a.gl_canonical_adaptive, 'experimental_gl_canonical_ram_clut':a.gl_canonical_ram_clut},indent=2)+'\n')
        return rc  # Preserve native probe exit: complete=0, budget=3, fault/deadlock=4.

if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, TypeError) as e:
        print('Native title launch failed:',e,file=sys.stderr)
        sys.exit(2)
