#!/usr/bin/env python3
"""Incremental native runtime build and regression verification (Linux/Ninja)."""
import argparse
import os
from pathlib import Path
import subprocess
import sys

SOURCE = Path(__file__).resolve().parents[1]


def jobs():
    cpu = len(os.sched_getaffinity(0)) if hasattr(os, 'sched_getaffinity') else (os.cpu_count() or 1)
    try:
        quota, period = Path('/sys/fs/cgroup/cpu.max').read_text().split()
        if quota != 'max':
            cpu = min(cpu, max(1, int(quota) // int(period)))
    except (OSError, ValueError):
        pass
    try:
        available = int(next(line.split()[1] for line in Path('/proc/meminfo').read_text().splitlines()
                             if line.startswith('MemAvailable:'))) * 1024
    except (OSError, ValueError, StopIteration):
        available = 2 * 1024**3
    try:
        limit = Path('/sys/fs/cgroup/memory.max').read_text().strip()
        if limit != 'max':
            available = min(available, max(0, int(limit) - int(Path('/sys/fs/cgroup/memory.current').read_text())))
    except (OSError, ValueError):
        pass
    # Reserve 512 MiB and budget about 1 GiB per compiler process. Users can
    # choose a lower/higher value if their toolchain has different requirements.
    return max(1, min(cpu, (available - 512 * 1024**2) // 1024**3))


def run(command):
    print('+', ' '.join(map(str, command)), flush=True)
    subprocess.run(list(map(str, command)), check=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('build', type=Path)
    p.add_argument('--stage', choices=('targeted', 'checkpoint', 'clean'), default='checkpoint')
    p.add_argument('--target', action='append', default=[], help='CMake test target; repeat for targeted stage')
    p.add_argument('--tests', help='CTest selection regex, required for targeted stage')
    p.add_argument('--jobs', type=int, default=jobs())
    p.add_argument('--junit', type=Path, help='Optional fresh CTest JUnit output')
    a = p.parse_args()
    build = a.build.resolve()
    if build.is_relative_to(SOURCE) or SOURCE.is_relative_to(build) or a.jobs < 1:
        p.error('Use a separate build directory and a positive job count')
    if a.stage == 'targeted':
        if not a.target or not a.tests:
            p.error('Targeted stage requires --target and --tests')
    elif a.target or a.tests:
        p.error('Checkpoint and clean stages may not omit any tests or targets')
    if a.stage == 'clean' and build.exists():
        p.error('Clean stage requires a new build directory (does not delete anything)')
    if a.junit and a.junit.exists():
        p.error('Use a new JUnit output path so stale results cannot be mistaken for this run')
    run(['cmake', '-S', SOURCE, '-B', build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
         '-DPSPRECOMP_BUILD_TESTS=ON', f'-DPSPRECOMP_COMPILE_JOBS={a.jobs}',
         '-DPSP_NATIVEMAKER_BOOT_GENERATED_DIR='])
    cmd = ['cmake', '--build', build, '--parallel', a.jobs]
    if a.stage == 'targeted':
        cmd += ['--target', *a.target]
    run(cmd)
    cmd = ['ctest', '--test-dir', build, '--parallel', a.jobs, '--output-on-failure', '--no-tests=error']
    if a.tests:
        cmd += ['-R', a.tests]
    if a.junit:
        cmd += ['--output-junit', a.junit.resolve()]
    run(cmd)
    print('Targeted results only; full checkpoint validation still required.' if a.stage == 'targeted'
          else 'Fresh complete configured regression suite passed.')


if __name__ == '__main__':
    try:
        main()
    except subprocess.CalledProcessError as exc:
        sys.exit(exc.returncode or 1)
