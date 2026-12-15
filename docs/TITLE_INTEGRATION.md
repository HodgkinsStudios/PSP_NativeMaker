# Experimental title integration

This workflow is intended for developers with their own trusted, legally obtained decrypted ELF/PRX. Encrypted EBOOT, ISO conversion and decryption are outside this release. No games or firmware are provided.

Build the exact source in Release mode, with LTO and optional unchecked write-watch/production fast paths disabled (defaults). The runtime and generated code must use compatible host compilers and C++ ABI.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DPSPRECOMP_BUILD_TESTS=OFF
cmake --build build --parallel 2
python3 tools/build_native_title.py /absolute/private/program.elf \
  --build-dir "$PWD/build" --output /absolute/private/native-profile \
  --module-id example --ram-mib 32
python3 tools/run_native_title.py /absolute/private/native-profile /absolute/private/program.elf \
  --session /absolute/private/session-01 --slices 100000 --sample-slices 4000
```

The output and session directories must be new and outside the source tree. The builder audits imports, generates C++, compiles the native units and records exact executable/registry hashes and build settings. The runner validates identity and creates private logs and a fresh writable `ms0` by default. Use `--ms0 /absolute/private/memory-stick` to reuse an existing dedicated memory-stick directory. An optional separate `--native-savedata-root /absolute/private/native-save` enables limited native-only AUTOLOAD/AUTOSAVE; neither option implies original PSP savedata compatibility. Both directories must be disjoint from protected paths and are locked by the runner. Optionally specify `--disc /absolute/private/disc` for a read-only mount. Strict import preflight is the default. `--diagnostic` on the builder and `--allow-missing` on the runner are explicit diagnostic exceptions; an executed missing import still faults. `--interactive` enables headless pause/run commands. Exit 3 from a bounded native run can indicate a budget result rather than a fault; read the trace.

### Controlled optimization

`--unit-span` defaults to `0x20000`; `--aot-opt` defaults to `0`. `--aot-unit-opt generated_unit_NNNN:1` and `--aot-address-opt START:END:0|1|2` override complete generated units. Ranges are half-open and must exactly cover whole registered units; conflicting/overlapping overrides fail. The manifest records actual levels. Smaller physical units alone can change logical scheduling; opt-in `--unit-span 0x8000 --logical-span 0x20000` retains the larger logical span in scheduled mode. The logical span must be a larger multiple of the physical span. Legacy unscheduled execution is rejected for logical-split generation.

`tools/plan_aot_profile.py --help` describes the deterministic profile planner. It validates source and target registered entry sets, profile snapshots and whole-unit mappings; `--keep-range` preserves explicit prior selections and `--min-samples` excludes sparsely sampled units. It proposes overrides, never changes defaults. Measure quiet matched runs with fresh sessions, compare guest-state and framebuffer records, and distinguish compiler-resource gains from execution speed. Profiling is not a speed benchmark. Any new configuration is unverified until tested on the target workload.

See [host and graphics](HOST_AND_GRAPHICS.md) for the window and media options. Do not share private build outputs, traces, assets or generated commercial code.
