# Incremental regression development (Linux/Ninja)

Static AOT remains mandatory. Runtime and generated test programs remain independently compiled. The default libraries remain static and keep their original file names and symbols, so external title relinkers do not need a new ABI. The translator links only analysis, guest-memory and shared diagnostic identity code, not the execution engine. A runtime-only source change will rebuild the affected object, recreate the archive, and relink affected executables, without recompiling unchanged test objects or regenerating synthetic AOT fixtures. A translator, common dependency, generator option or header change can legitimately rebuild more. Auto-codegen already writes generated source only when contents change; this behavior is retained.

## Three stages

Use a dedicated out-of-source synthetic test build, not a private game build. Python 3.11+ and CMake/Ninja are required for the helper. `ccache` is used automatically if installed and no other compiler launcher is configured. No ccache is required for incremental Ninja builds. Never enable ccache sloppiness or ignore dependency changes.

```sh
# Build changed runtime and relevant test targets; run those tests freshly.
python3 tools/run_regressions.py /absolute/generic-build --stage targeted \
  --target nativemaker_aot_fixture --target psprecomp_tests \
  --tests '^(nativemaker_aot_fixture|psprecomp_tests)$'
# Before completing any checkpoint, build all pending targets and execute ALL tests.
python3 tools/run_regressions.py /absolute/generic-build --stage checkpoint \
  --junit /absolute/new-regressions.xml
# Periodically and after major toolchain/ABI/translator changes, fresh directory.
python3 tools/run_regressions.py /absolute/new-clean-build --stage clean
```

The helper limits compile parallelism by CPU affinity, cgroup CPU quota and available RAM. `--jobs N` overrides it. It never accepts prior test reports as current evidence. The complete suite includes any newly added tests. Compare the registered CTest inventory and full results to the prior checkpoint; no existing tests may be removed, disabled or silently excluded. On platforms other than Linux use the original CMake workflow; the CMake target refactor keeps existing static libraries. Shared-library migration is deliberately deferred until ABI and platform behavior can be validated; static relinking is the lower-risk first stage.

## Optional verified build snapshot across sessions

Only snapshot the **generic synthetic regression build**. Do not cache private generated title code or use a directory containing user files. Retain source separately as authoritative. A snapshot is not evidence of passing tests and is never a substitute for building/running the current suite.

```sh
python3 tools/regression_cache.py snapshot --source "$PWD" --build /absolute/generic-build \
  --archive /absolute/new-cache.tar.gz
# Preserve reported archive SHA-256 in the checkpoint's verified delivery manifest.
# Restore exact source at the ORIGINAL absolute source path and use the ORIGINAL build path.
python3 tools/regression_cache.py restore --source "$PWD" --build /absolute/generic-build \
  --archive /absolute/new-cache.tar.gz --sha256 EXPECTED_SHA256
python3 tools/run_regressions.py /absolute/generic-build --stage checkpoint
```

The snapshot preserves Ninja dependency/command databases, objects, generated synthetic fixtures, executables and exact file timestamps, modes and content hashes. Restore checks trusted archive SHA256, exact source inventory, source/build paths, host architecture, relevant environment variables, tool binaries, system package identity and recorded external header dependencies. It refuses modified source or incompatible environment rather than risking stale objects. It requires a nonexistent destination. Restore first, then edit source normally. The same-path restriction is intentional: CMake and generated test metadata contain absolute paths. When paths/toolchain differ, use a fresh build; a separately preserved ccache directory can help if ccache is installed (do not copy an untrusted cache). The tool does not promise portability across OS/toolchains. External tools/plugins not represented in the fingerprint require a clean build when changed.

Package the cache separately from source; if larger than 50,000,000 bytes, split and record each part and reconstructed checksum per checkpoint policy. Exclude commercial game data, firmware, private AOT and saves. Upload verification and source restoration remain mandatory. Do not publish private checkpoint material. See the synthetic cache regression for a round-trip and a deliberate runtime regression detected by an unchanged compiled test object.
