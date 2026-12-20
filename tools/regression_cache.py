#!/usr/bin/env python3
"""Verified, same-path Ninja build snapshots for independent synthetic tests.

Never use a title build directory. Cache is optional; source is authoritative.
Restore the exact checkpoint source before restoring its cache, then edit normally.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def inventory(root, source=False):
    result = {}
    for directory, dirs, files in os.walk(root):
        if source:
            dirs[:] = [d for d in dirs if d not in {'.git', '__pycache__'}]
        for name in dirs + files:
            path = Path(directory) / name
            if path.is_symlink() or not (path.is_dir() or path.is_file()):
                raise ValueError(f'Unsupported cache entry: {path}')
        for name in files:
            path = Path(directory) / name
            info = path.stat()
            result[path.relative_to(root).as_posix()] = {
                'sha256': sha(path), 'mtime_ns': info.st_mtime_ns,
                'mode': stat.S_IMODE(info.st_mode), 'size': info.st_size}
    return result


def same_content(expected, actual):
    return expected.keys() == actual.keys() and all(
        all(expected[k][field] == actual[k][field] for field in ('sha256', 'size', 'mode'))
        for k in expected)


def config(build):
    entries = {}
    for line in (build / 'CMakeCache.txt').read_text().splitlines():
        if line and not line.startswith(('#', '//')) and '=' in line and ':' in line.split('=', 1)[0]:
            key, value = line.split('=', 1)
            entries[key.split(':', 1)[0]] = value
    return entries


def validate_build(source, build):
    cfg = config(build)
    if cfg.get('CMAKE_HOME_DIRECTORY') != str(source) or cfg.get('CMAKE_GENERATOR') != 'Ninja':
        raise ValueError('Expected a single-config Ninja build of this exact source')
    if cfg.get('PSPRECOMP_BUILD_TESTS') != 'ON':
        raise ValueError('Regression tests must be enabled')
    if cfg.get('PSP_NATIVEMAKER_BOOT_GENERATED_DIR'):
        raise ValueError('Private generated title code must never enter a generic cache')
    return cfg


def external_fingerprint(source, build, cfg):
    # Include system header dependencies Ninja actually recorded, compiler,
    # linker and CMake executables, and host package/OS identity. Reject a
    # changed/missing dependency rather than accepting a stale object.
    deps = subprocess.check_output(['ninja', '-C', str(build), '-t', 'deps'], text=True)
    paths = set()
    for line in deps.splitlines():
        if line.startswith('    '):
            p = Path(line.strip())
            if not p.is_absolute():
                p = build / p
            p = p.resolve()
            if not p.is_relative_to(source) and not p.is_relative_to(build):
                paths.add(p)
    for key in ('CMAKE_CXX_COMPILER', 'CMAKE_C_COMPILER', 'CMAKE_AR', 'CMAKE_RANLIB',
                'CMAKE_LINKER', 'CMAKE_MAKE_PROGRAM', 'CMAKE_COMMAND', 'CMAKE_CTEST_COMMAND',
                'PSPRECOMP_CCACHE_EXECUTABLE', 'CMAKE_CXX_COMPILER_LAUNCHER'):
        val = cfg.get(key, '')
        if val and not val.endswith('-NOTFOUND'):
            p = Path(val)
            if not p.is_absolute():
                found = shutil.which(val)
                if not found:
                    raise ValueError(f'Unknown tool {val}')
                p = Path(found)
            paths.add(p.resolve())
    for key in ('CMAKE_CXX_COMPILER', 'CMAKE_C_COMPILER'):
        compiler = cfg.get(key)
        if compiler:
            for name in ('cc1', 'cc1plus', 'as', 'ld', 'collect2', 'libstdc++.so', 'libgcc_s.so.1'):
                flag = '-print-file-name=' if '.so' in name else '-print-prog-name='
                value = subprocess.check_output([compiler, flag + name], text=True).strip()
                found = value if Path(value).is_absolute() else shutil.which(value)
                if found and Path(found).is_file():
                    paths.add(Path(found).resolve())
    for name in ('/etc/os-release', '/var/lib/dpkg/status', '/etc/ld.so.cache'):
        p = Path(name)
        if p.is_file():
            paths.add(p.resolve())
    return {str(p): sha(p) for p in sorted(paths)}


def host_environment():
    keys = ('PATH', 'CC', 'CXX', 'CFLAGS', 'CXXFLAGS', 'CPPFLAGS', 'LDFLAGS',
            'CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH', 'LIBRARY_PATH',
            'LD_LIBRARY_PATH', 'LD_PRELOAD', 'CMAKE_PREFIX_PATH', 'CCACHE_CONFIGPATH',
            'CCACHE_BASEDIR', 'CCACHE_COMPILERCHECK', 'CCACHE_SLOPPINESS')
    return {'machine': os.uname().machine, 'system': os.uname().sysname,
            'environment': {k: os.environ.get(k) for k in keys}}


def snapshot(source, build, archive):
    if archive.exists() or archive.is_relative_to(source) or archive.is_relative_to(build):
        raise ValueError('Snapshot must be a new file outside both trees')
    cfg = validate_build(source, build)
    # Require a finished current build, not one captured mid-compilation.
    status = subprocess.check_output(['ninja', '-C', str(build), '-n'], text=True)
    if 'no work to do.' not in status:
        raise ValueError('Build is not up to date; finish the full build first')
    meta = {'format': 1, 'source': str(source), 'build': str(build),
            'host': host_environment(), 'external': external_fingerprint(source, build, cfg),
            'source_files': inventory(source, source=True), 'build_files': inventory(build)}
    import io
    data = json.dumps(meta, sort_keys=True).encode()
    tmp = archive.with_name(archive.name + '.tmp')
    try:
        with tarfile.open(tmp, 'w:gz', compresslevel=3, format=tarfile.PAX_FORMAT) as tar:
            member = tarfile.TarInfo('manifest.json'); member.size = len(data)
            tar.addfile(member, io.BytesIO(data))
            for name in sorted(meta['build_files']):
                tar.add(build / name, arcname='build/' + name, recursive=False)
        if (not same_content(meta['source_files'], inventory(source, source=True)) or
                not same_content(meta['build_files'], inventory(build))):
            raise ValueError('Source or build changed during snapshot')
        tmp.rename(archive)
    finally:
        tmp.unlink(missing_ok=True)
    print(f'Snapshot: {archive} ({archive.stat().st_size} bytes, SHA256 {sha(archive)})')


def restore(source, build, archive, expected_sha):
    if build.exists():
        raise ValueError('Restore requires a nonexistent build directory')
    if sha(archive) != expected_sha.lower():
        raise ValueError('Snapshot archive SHA256 mismatch')
    build.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.regression-restore-', dir=build.parent) as temp:
        stage = Path(temp)
        with tarfile.open(archive, 'r:gz') as tar:
            first = tar.next()
            if not first or first.name != 'manifest.json' or not first.isfile():
                raise ValueError('Missing cache manifest')
            meta = json.load(tar.extractfile(first))
            if (meta['format'] != 1 or meta['source'] != str(source) or meta['build'] != str(build)
                    or meta['host'] != host_environment()):
                raise ValueError('Cache path or environment differs; use a clean build')
            if not same_content(meta['source_files'], inventory(source, source=True)):
                raise ValueError('Source differs; restore the exact checkpoint source first')
            for name, digest in meta['external'].items():
                if not Path(name).is_file() or sha(Path(name)) != digest:
                    raise ValueError(f'External dependency changed: {name}')
            seen = set()
            while (member := tar.next()) is not None:
                rel = PurePosixPath(member.name)
                if (not member.isfile() or len(rel.parts) < 2 or rel.parts[0] != 'build'
                        or '..' in rel.parts or rel.is_absolute()):
                    raise ValueError('Unsafe cache member')
                name = PurePosixPath(*rel.parts[1:]).as_posix()
                if name not in meta['build_files'] or name in seen:
                    raise ValueError('Unexpected or duplicate cache member')
                info = meta['build_files'][name]
                if member.size != info['size']:
                    raise ValueError('Cache member size mismatch')
                dst = stage / name
                dst.parent.mkdir(parents=True, exist_ok=True)
                with dst.open('xb') as out:
                    shutil.copyfileobj(tar.extractfile(member), out)
                if sha(dst) != info['sha256']:
                    raise ValueError('Cache member SHA256 mismatch')
                dst.chmod(info['mode'])
                os.utime(dst, ns=(info['mtime_ns'], info['mtime_ns']))
                seen.add(name)
            if seen != set(meta['build_files']):
                raise ValueError('Incomplete cache snapshot')
        validate_build(source, stage)
        # Source contents/modes were verified; restore exact timestamps so
        # Ninja can safely use its recorded dependency and command database.
        for name, info in meta['source_files'].items():
            os.utime(source / name, ns=(info['mtime_ns'], info['mtime_ns']))
        stage.rename(build)
    print('Verified cache restored. Run CMake/Ninja and all tests before accepting results.')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('action', choices=('snapshot', 'restore'))
    p.add_argument('--source', required=True, type=Path)
    p.add_argument('--build', required=True, type=Path)
    p.add_argument('--archive', required=True, type=Path)
    p.add_argument('--sha256', help='Required trusted archive hash for restore')
    args = p.parse_args()
    source, build, archive = (v.resolve() for v in (args.source, args.build, args.archive))
    if not source.is_dir() or build.is_relative_to(source) or source.is_relative_to(build):
        p.error('Source and build must be separate trees')
    if args.action == 'snapshot':
        snapshot(source, build, archive)
    else:
        if not args.sha256:
            p.error('Restore requires --sha256')
        restore(source, build, archive, args.sha256)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError, tarfile.TarError) as exc:
        print(f'Cache rejected: {exc}', file=sys.stderr)
        sys.exit(1)
