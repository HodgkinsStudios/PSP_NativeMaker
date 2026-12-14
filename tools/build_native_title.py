#!/usr/bin/env python3
"""Prepare a private native diagnostic executable from a user-owned ELF/PRX.

Requires a Release CMake build of this exact source. No game data is copied into
this source tree. This is an experimental integration helper, not a stable ABI.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys

SOURCE = Path(__file__).resolve().parent.parent


def digest(path):
    h = hashlib.sha256()
    with path.open('rb') as f:
        for block in iter(lambda: f.read(1024 * 1024), b''):
            h.update(block)
    return h.hexdigest()


def number(value):
    if not re.fullmatch(r'(?:0[xX][0-9a-fA-F]+|[0-9]+)', value):
        raise argparse.ArgumentTypeError('expected an unsigned decimal or hex integer')
    n = int(value, 16 if value.lower().startswith('0x') else 10)
    if n > 0xffffffff:
        raise argparse.ArgumentTypeError('integer exceeds 32 bits')
    return n


def unit_optimization(value):
    # A concrete generated unit basename, never a path or arbitrary flags.
    match = re.fullmatch(r'(generated_unit_[0-9]{4,}):([012])', value)
    if not match:
        raise argparse.ArgumentTypeError('expected generated_unit_NNNN:0|1|2')
    return match.groups()


def address_optimization(value):
    # Half-open physical guest-address range; no shell syntax or partial units.
    fields = value.split(':')
    if len(fields) != 3 or fields[2] not in ('0','1','2'):
        raise argparse.ArgumentTypeError('expected START:END:0|1|2')
    start, end = map(number, fields[:2])
    if start >= end or (start | end) & 3:
        raise argparse.ArgumentTypeError('optimization range must be increasing and 4-byte aligned')
    return start, end, fields[2]


def address_unit_optimizations(units, ranges, unit_overrides):
    """Resolve whole generated-unit spans exactly; never broaden a hot range.

    Read the generator's actual registered base/span, not a guessed load base
    or ordinal. A range may include holes between registered units, but both
    endpoints must be exact unit boundaries and every intersecting unit must
    fit wholly inside the range. Conflicts are errors even at equal levels.
    """
    if not ranges:
        return dict(unit_overrides)
    pattern = re.compile(r'runtime\.register_generated_unit\((\d+)u, (0x[0-9A-Fa-f]+)u, (\d+)u,')
    layout = []
    for unit in units:
        found = pattern.findall(unit.read_text())
        if len(found) != 1:
            raise ValueError(f'missing or ambiguous registration in {unit.stem}')
        index, addr, span = int(found[0][0]), int(found[0][1],16), int(found[0][2])
        if unit.stem != f'generated_unit_{index:04d}' or not span or (addr | span) & 3 or addr+span > 0x100000000:
            raise ValueError(f'invalid generated unit registration: {unit.stem}')
        layout.append((addr, addr+span, unit.stem))
    layout.sort()
    if any(a[1] > b[0] for a,b in zip(layout,layout[1:])):
        raise ValueError('overlapping generated unit registrations')
    ordered = sorted(ranges)
    if any(a[1] > b[0] for a,b in zip(ordered,ordered[1:])):
        raise ValueError('overlapping optimization address ranges')
    overrides = dict(unit_overrides)
    for start,end,level in ordered:
        covered = [u for u in layout if u[0] < end and start < u[1]]
        if not covered or covered[0][0] != start or covered[-1][1] != end or any(u[0] < start or u[1] > end for u in covered):
            raise ValueError(f'optimization range {start:#x}:{end:#x} must cover complete registered units with exact endpoints')
        for _,_,name in covered:
            if name in overrides:
                raise ValueError(f'conflicting optimization overrides for {name}')
            overrides[name] = level
    return overrides


def inside(path, root):
    return path == root or root in path.parents


def run(args, **kwargs):
    print('+', ' '.join(str(x) for x in args), flush=True)
    return subprocess.run([str(x) for x in args], check=True, **kwargs)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('image', type=Path, help='Decrypted user-owned ELF/PRX')
    p.add_argument('--build-dir', type=Path, required=True, help='Prepared Release CMake build directory')
    p.add_argument('--output', type=Path, required=True, help='New private directory outside source tree')
    p.add_argument('--module-id', default='title')
    p.add_argument('--load-base', type=number, default=0x08804000)
    p.add_argument('--unit-span', type=number, default=0x20000)
    p.add_argument('--logical-span', type=number, help='Experimental scheduled-only logical partition span; larger multiple of physical --unit-span')
    p.add_argument('--ram-mib', type=int, choices=(32,64), default=32)
    p.add_argument('--entry-stack', type=number, default=0x80000)
    p.add_argument('--entry-priority', type=number, default=32)
    p.add_argument('--aot-opt', choices=('0','1','2'), default='0', help='Experimental portable AOT compiler optimization level; default 0')
    p.add_argument('--aot-unit-opt', type=unit_optimization, action='append', default=[], help='Override one generated unit optimization; repeat for selected units')
    p.add_argument('--aot-address-opt', type=address_optimization, action='append', default=[], help='Override exact whole generated units by half-open guest START:END:0|1|2 range')
    p.add_argument('--aot-cxx', default='clang++')
    p.add_argument('--host-cxx', default='c++')
    p.add_argument('--x11', action='store_true', help='Also build optional X11 keyboard/window frontend (requires libx11-dev)')
    p.add_argument('--diagnostic', action='store_true', help='Permit missing/unknown import audit for diagnostic build only')
    a = p.parse_args()
    unit_overrides = dict(a.aot_unit_opt)
    if len(unit_overrides) != len(a.aot_unit_opt):
        p.error('duplicate generated unit optimization override')
    if os.name != 'posix':
        p.error('this helper currently requires a POSIX host')
    if not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*', a.module_id):
        p.error('invalid module identifier')
    if not (0x08800000 <= a.load_base < 0x08000000 + a.ram_mib * 1024 * 1024) or a.load_base & 0xfff:
        p.error('load base must be page aligned inside selected PSP user RAM')
    if not a.unit_span or a.unit_span & 3:
        p.error('unit span must be nonzero and 4-byte aligned')
    if a.logical_span is not None and (a.logical_span <= a.unit_span or a.logical_span % a.unit_span):
        p.error('logical span must be a larger multiple of unit span')
    if not 512 <= a.entry_stack <= 0x1000000 or a.entry_stack & 15 or not 8 <= a.entry_priority <= 119:
        p.error('invalid entry stack or priority')
    image = a.image.resolve(strict=True)
    build = a.build_dir.resolve(strict=True)
    out = a.output.resolve()
    if not image.is_file() or out.exists() or inside(out, SOURCE) or inside(image, out):
        p.error('image must exist and output must be a new directory outside source')
    cache = (build/'CMakeCache.txt').read_text()
    if f'CMAKE_HOME_DIRECTORY:INTERNAL={SOURCE}' not in cache.splitlines() or 'CMAKE_BUILD_TYPE:STRING=Release' not in cache.splitlines():
        p.error('build directory must be a Release build of this exact source tree')
    # Manual generated-unit compilation does not inherit CMake's optional
    # global AOT definitions or compiler-specific LTO object representation.
    for option in ('PSPRECOMP_LTO','PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH','PSPRECOMP_AOT_PRODUCTION_FASTPATHS'):
        if f'{option}:BOOL=OFF' not in cache.splitlines():
            p.error(f'{option} must be OFF for this experimental builder')
    # Refresh the tools/libraries first so the host and generator use this tree.
    run(['cmake','--build',build,'--target','psp_recomp','psp_import_audit','psp_nativemaker_runtime','-j1'])
    recomp, audit, runtime, core = [build/x for x in ('psp_recomp','psp_import_audit','libpsp_nativemaker_runtime.a','libpsprecomp_core.a')]
    out.mkdir(parents=True, exist_ok=False)
    gen, obj = out/'gen', out/'obj'
    gen.mkdir(); obj.mkdir()
    source_hash = digest(image)
    audit_run = subprocess.run([str(audit), str(image), hex(a.load_base), str(a.ram_mib)], capture_output=True, text=True)
    (out/'import_audit.tsv').write_text(audit_run.stdout)
    (out/'import_audit.log').write_text(audit_run.stderr)
    if audit_run.returncode != 0 and (not a.diagnostic or audit_run.returncode not in (1,2)):
        raise RuntimeError('import audit not complete; inspect private audit logs; --diagnostic is explicit opt-in')
    gen_args = [recomp,image,'--auto',gen,hex(a.load_base),hex(a.unit_span),a.module_id,a.ram_mib]
    if a.logical_span is not None:
        gen_args.append(hex(a.logical_span))
    run(gen_args)
    units = sorted(gen.glob('generated_unit_*.cpp'))
    registry = gen/'generated_registry.cpp'
    report = json.loads((gen/'auto_codegen_report.json').read_text())
    if not units or len(units) != report['translation_units'] or report.get('ram_mib') != a.ram_mib or report.get('logical_span_bytes') != a.logical_span or not registry.is_file():
        raise RuntimeError('generated source set incomplete')
    unknown = unit_overrides.keys() - {unit.stem for unit in units}
    if unknown:
        raise ValueError('optimization override refers to nonexistent generated unit(s): ' + ', '.join(sorted(unknown)))
    unit_overrides = address_unit_optimizations(units, a.aot_address_opt, unit_overrides)
    unit_levels = {unit.stem:'-O'+unit_overrides.get(unit.stem,a.aot_opt) for unit in [*units,registry]}
    objects = []
    for unit in [*units,registry]:
        dest = obj/(unit.stem+'.o')
        run([a.aot_cxx,'-std=c++20',unit_levels[unit.stem],'-DNDEBUG','-I',SOURCE/'include','-I',gen,'-c',unit,'-o',dest])
        objects.append(dest)
    host = obj/'boot_probe.o'
    run([a.host_cxx,'-pthread','-std=c++20','-O3','-DNDEBUG','-DPSP_NATIVEMAKER_POSIX_IO=1',
         '-DPSP_NATIVEMAKER_BOOT_NAMESPACE=psprecomp::module_'+a.module_id,
         '-I',SOURCE/'include','-c',SOURCE/'tools/boot_probe.cpp','-o',host])
    temporary = out/'native_title.tmp'
    run([a.host_cxx,'-pthread','-O3','-DNDEBUG',host,*objects,runtime,core,'-o',temporary])
    if digest(image) != source_hash:
        raise RuntimeError('image changed during build; do not use this output')
    executable = out/'native_title'
    temporary.rename(executable)
    extra_artifacts = []
    if a.x11:
        window_obj = obj/'window_probe.o'
        window_exe = out/'native_title_window'
        run([a.host_cxx,'-pthread','-std=c++20','-O3','-DNDEBUG','-DPSP_NATIVEMAKER_POSIX_IO=1',
             '-DPSP_NATIVEMAKER_BOOT_NAMESPACE=psprecomp::module_'+a.module_id,
             '-I',SOURCE/'include','-c',SOURCE/'tools/window_probe.cpp','-o',window_obj])
        run([a.host_cxx,'-pthread','-O3','-DNDEBUG',window_obj,*objects,runtime,core,'-lX11','-o',window_exe])
        extra_artifacts.append(window_exe)
    manifest = {'format':'psp-nativemaker-experimental-build-v1', 'source_image_sha256':source_hash,
                'module_id':a.module_id,'load_base':hex(a.load_base),'unit_span':a.unit_span,
                'ram_mib':a.ram_mib,'entry_stack':a.entry_stack,'entry_priority':a.entry_priority,
                'aot_optimization':'-O'+a.aot_opt, 'aot_unit_optimizations':unit_levels,
                'aot_address_optimizations':[{'start':hex(start),'end':hex(end),'level':'-O'+level} for start,end,level in a.aot_address_opt], 'import_audit_exit':audit_run.returncode,'diagnostic_build':a.diagnostic,
                'artifacts_sha256':{x.name:digest(x) for x in (recomp,audit,runtime,core,executable,gen/'auto_codegen_report.json',*extra_artifacts)},
                'compiler_versions':{k:subprocess.check_output([v,'--version'],text=True).splitlines()[0] for k,v in [('aot',a.aot_cxx),('host',a.host_cxx)]}}
    if a.logical_span is not None:
        manifest['logical_span'] = a.logical_span
    (out/'build_manifest.json').write_text(json.dumps(manifest, indent=2)+'\n')
    print('Private diagnostic executable:', executable)
    print('Run with the same image and profile:', executable, image, '--ram-mib',a.ram_mib,'--entry-stack',a.entry_stack,'--entry-priority',a.entry_priority)
    print('Strict runtime imports by default. --allow-missing is diagnostic only; unresolved calls still fault.')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as e:
        print('Native title build failed:', e, file=sys.stderr)
        sys.exit(1)
