# Architecture

PSP_NativeMaker separates static translation, execution ABI and guest services from title-specific integration.

## System layers

| Layer | Source | Responsibility |
|---|---|---|
| Analysis | `src/elf32.cpp`, `src/program_analysis.cpp`, `src/decoder.cpp` | ELF/PRX parsing, supported relocation and control-flow analysis, instruction decode |
| Translation | `tools/codegen_main.cpp` | Emit C++ translation units, entry registration, safe points and import wrappers |
| Execution | `include/psprecomp/`, `src/runtime.cpp`, `src/guest_memory.cpp` | Allegrex state, guest addresses, exact PC dispatch, memory and import helpers |
| System runtime | `include/psp_nativemaker/`, `src/nativemaker/` | Modules, kernel objects, virtual clock, scheduler, devices, media, firmware and graphics |
| Host | `tools/boot_probe.cpp`, `tools/window_probe.cpp`, `host_api.h` | Native session composition, diagnostics, input, presentation and optional audio |
| Profile tooling | `tools/build_native_title.py`, `tools/run_native_title.py`, `tools/plan_aot_profile.py` | Source-bound manifests, build, isolated execution, controlled optimization |

## Execution model

The generated functions execute compiled C++ with explicit guest registers and memory. Scheduled execution charges logical block boundaries, materializes state at visibility points, and resumes via registered guest PCs. `--logical-span` allows smaller physical source files while retaining logical boundaries; this mode requires scheduled execution. It is not dynamic recompilation. No interpreter/JIT fallback is supplied.

`ModuleLoader` checks executable identity, segments and supported relocation; `Runtime` registers native entry points and imports. `NativeSession` composes the selected services and boot configuration. The scheduler advances virtual time under explicit host budgets. This model is deterministic for covered cases, not cycle-accurate PSP timing. Unsupported execution is diagnosed rather than hidden by forced readiness.

The software GE is the reference model for experimental hardware and compute comparisons, not a hardware-verified oracle for every PSP state. Guest memory coherence, framebuffer/texture feedback and event-local ownership constrain batching. Optional OpenGL paths do not change the default software renderer.

Profiles own external executable/data identity, isolated memory-stick storage, compile options and optional native extensions. Never place title-specific addresses or guest data in the generic runtime. Generated modules and runtime must be rebuilt together when generated-facing headers or ABI change. The C host table v1 is experimental and does not stabilize the generated C++ ABI. Concurrent execution of multiple runtime instances is not certified. See [host API](HOST_API.md) and [capabilities](CAPABILITIES.md).
