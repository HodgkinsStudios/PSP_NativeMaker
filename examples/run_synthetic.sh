#!/usr/bin/env bash
set -euo pipefail
root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
build="${1:-$root/build}"
if [[ "$build" != /* ]]; then build="$PWD/$build"; fi
if [[ ! -f "$build/CMakeCache.txt" ]]; then
  cmake -S "$root" -B "$build" -DCMAKE_BUILD_TYPE=Release -DPSPRECOMP_BUILD_TESTS=ON
fi
cmake --build "$build" --target psp_analyze nativemaker_aot_fixture --parallel "${JOBS:-2}"
"$build/psp_analyze" "$build/aot_fixture/fixture.elf" "$build/aot_fixture/example_analysis.json"
cat "$build/aot_fixture/example_analysis.json"
"$build/nativemaker_aot_fixture" "$build/aot_fixture/fixture.elf"
