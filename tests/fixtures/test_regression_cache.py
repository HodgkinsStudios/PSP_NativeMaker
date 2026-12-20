#!/usr/bin/env python3
"""Synthetic cache verification; no commercial data or prior test results."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

TOOL = Path(sys.argv.pop(1)).resolve()


class CacheTest(unittest.TestCase):
    def test_round_trip_and_rejections(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            src, build = root / 'source', root / 'build'
            src.mkdir()
            (src / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.20)
project(CacheFixture LANGUAGES CXX)
option(PSPRECOMP_BUILD_TESTS "" ON)
add_library(runtime STATIC runtime.cpp)
add_executable(regression test.cpp)
target_link_libraries(regression PRIVATE runtime)
enable_testing()
add_test(NAME fixture COMMAND regression)
''')
            runtime = src / 'runtime.cpp'
            runtime.write_text('int value(){return 17;}\n')
            (src / 'test.cpp').write_text('int value(); int main(){return value()==17?0:1;}\n')
            archive = root / 'cache.tar.gz'

            def run(*cmd, expected=0):
                result = subprocess.run([str(x) for x in cmd], text=True, capture_output=True)
                self.assertEqual(result.returncode, expected, result.stdout + result.stderr)
                return result.stdout

            def cache(action, *extra, target=build, expected=0):
                return run(sys.executable, TOOL, action, '--source', src, '--build', target,
                           '--archive', archive, *extra, expected=expected)

            run('cmake', '-S', src, '-B', build, '-G', 'Ninja')
            run('cmake', '--build', build)
            run('ctest', '--test-dir', build, '--output-on-failure')
            obj = build / 'CMakeFiles/regression.dir/test.cpp.o'
            old_obj = (obj.read_bytes(), obj.stat().st_mtime_ns)
            cache('snapshot')
            digest = hashlib.sha256(archive.read_bytes()).hexdigest()
            shutil.rmtree(build)
            cache('restore', '--sha256', '0'*64, expected=1)
            cache('restore', '--sha256', digest, target=root/'other', expected=1)
            runtime.write_text('int value(){return 18;}\n')
            cache('restore', '--sha256', digest, expected=1)
            runtime.write_text('int value(){return 17;}\n')
            cache('restore', '--sha256', digest)
            self.assertEqual((obj.read_bytes(), obj.stat().st_mtime_ns), old_obj)
            self.assertIn('no work to do', run('ninja', '-C', build, '-n'))
            run('ctest', '--test-dir', build, '--output-on-failure')
            runtime.write_text('int value(){return 18;}\n')
            run('cmake', '--build', build)
            self.assertEqual((obj.read_bytes(), obj.stat().st_mtime_ns), old_obj)
            # Old test executable must now detect new runtime behavior; stale
            # binaries or stale recorded PASS would incorrectly pass this test.
            run('ctest', '--test-dir', build, '--output-on-failure', expected=8)
            runtime.write_text('int value(){return 17;}\n')
            run('cmake', '--build', build)
            run('ctest', '--test-dir', build, '--output-on-failure')


if __name__ == '__main__':
    unittest.main()
