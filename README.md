<p align="center">
  <img src="assets/logo/psp_nativemaker_logo.webp" width="300" alt="PSP_NativeMaker project logo">
</p>

<h1 align="center">PSP_NativeMaker</h1>

<p align="center"><strong>Static PSP recompilation. Native host execution.</strong></p>

**A static ahead-of-time recompilation toolkit and experimental native runtime for PSP software.**

![Version](https://img.shields.io/badge/version-0.1.0-blue) ![Status](https://img.shields.io/badge/status-developer%20preview-orange) ![Language](https://img.shields.io/badge/C%2B%2B-20-00599C) ![Platform](https://img.shields.io/badge/platform-Linux-lightgrey) ![License](https://img.shields.io/badge/license-MIT-green)

PSP_NativeMaker translates supported Allegrex/MIPS instructions into C++ ahead of time, compiles the result with a native host compiler, and connects it to a reusable PSP service runtime. It is designed for developers investigating native ports, executable analysis, and hardware behavior. It is not a PSP emulator with an interpreter or JIT fallback, nor a universal game converter.

> **0.1.0 developer preview.** System coverage, compatibility, host integration and performance are incomplete. This source distribution contains no commercial games, firmware images, generated commercial code, decryption utilities, or title-specific releases. Use only software you have the right to analyze and build.

## What is included

| Component | Preview capability |
|---|---|
| `psp_analyze` | Inspect ELF/PRX metadata and executable structure |
| `psp_recomp` | Generate native C++ from supported guest code, with explicit or automatic analysis |
| `psp_import_audit` | Preflight discovered imports against registered runtime services |
| `psprecomp_core` | Guest state, memory, instruction helpers, analysis, static native dispatch |
| `psp_nativemaker_runtime` | Experimental PSP kernel, scheduler, storage, graphics, audio/media and other services |
| Python tooling | Hash-bound title build/run manifests, replay diagnostics and profile-guided AOT selection |
| Host adapters | Headless diagnostics and optional Linux X11 keyboard/window/audio integration |

## Quick start — no game required

Linux x86-64 is the initial target. Install a C++20 compiler, CMake 3.20+, Ninja and Python 3. Optional tests use X11, Xvfb, Mesa and FFmpeg/FFplay.

```bash
sudo apt update
sudo apt install build-essential clang cmake ninja-build python3 libx11-dev xvfb xauth libegl1 libgl1 libgl1-mesa-dri ffmpeg
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure -j2
```

Run the original synthetic AOT demonstration (generated from source, not a bundled game):

```bash
bash examples/run_synthetic.sh build
```

It generates a tiny ELF, analyzes and translates it, compiles the C++ and checks the native result. Expected output includes `Generated native AOT executed: correct delay slots, registers, guest-memory writes and two interleaved AOT contexts`. See the [example guide](examples/README.md) and [quick start](docs/QUICK_START.md) for the individual stages.

## How it works

```mermaid
flowchart LR
    A[Decrypted PSP ELF or PRX] --> B[Analysis and import audit]
    B --> C[Static C++ generation]
    C --> D[Native host compiler]
    D --> E[Native executable]
    F[Core and PSP runtime libraries] --> E
    E --> G[Headless or X11 host]
    H[Owner-provided data and isolated storage] --> E
```

Generated code is linked against the matching runtime at build time. Unsupported instructions/imports, loader errors and execution faults require investigation; there is no dynamic translation fallback. The optional logical-partition mode separates generated C++ file size from scheduler-visible boundaries, while explicit compiler optimization ranges permit controlled comparisons. Both are experimental and opt-in.

## Recent runtime development (unreleased)

The current main-branch development update extends the 0.1.0 preview without changing the AOT architecture or release version:

- **Static code generation:** improved fixed-address ELF code discovery and Allegrex MADD/MSUB and VFPU VSGN lowering, with synthetic native fixtures. Some instruction and hardware edge cases remain unverified.
- **Kernel services:** module identity and thread ownership, toolchain metadata, language and confirmation-button settings, and buffered message pipes. Blocking message-pipe waits and some firmware edge cases remain incomplete.
- **Graphics Engine:** persistent matrix values and GE list descriptor validation, covered by synthetic rendering and service tests.
- **Regression tooling:** compatible build artifacts can be cached and reused while still executing the regression suite; see [incremental regression guidance](docs/INCREMENTAL_REGRESSIONS.md).
- **Storage:** exact-case disc lookup and validated original-sector sidecars, bounded file status, mount-confined remove/rmdir and Linux same-directory non-overwriting rename; optional persistent memory-stick and separate native-only AUTOLOAD/AUTOSAVE storage.
- **Firmware and CPU:** virtual power callbacks, nonblocking volatile-memory lock/unlock and aliases, virtual WLAN/MAC state, and VCRS/VDET static lowering; broader PSP timing and blocking waits remain incomplete.
- **Graphics:** experimental per-draw texture feedback snapshots and reference-checked scalar raster improvements. Optional synchronous 2–4 row workers are disabled by default; enable with `NATIVEMAKER_RASTER_WORKERS=4` for controlled comparisons; separately opt in to validated large textured rows with `NATIVEMAKER_TEXTURED_RASTER_WORKERS=4`. Optionally reuse renderer-owned threads with `NATIVEMAKER_RASTER_PERSISTENT_WORKERS=1`; serial and transient defaults are unchanged.
- **Host and diagnostics:** event-driven X11 keymap refresh, neutral input on focus loss, periodic guest/host progress, frame fingerprints, input counters and read-only thread-wait snapshots.
- **Audio:** allocated ATRAC context replacement and channel/nominal bitrate queries. Streaming loops and secondary buffers remain unsupported.

All changes are generic and exercised with asset-free fixtures. See the detailed [capabilities](docs/CAPABILITIES.md), [runtime compatibility notes](docs/DISC_LAYOUT_AND_FEEDBACK.md), [firmware notes](docs/POWER_WLAN_VFPU.md), [GE optimization notes](docs/GE_RASTER_OPTIMIZATION.md) and [ATRAC notes](docs/ATRAC_SERVICES.md). No commercial title data or generated title code is distributed.

## Documentation

| Start here | Reference |
|---|---|
| [Build and first program](docs/QUICK_START.md) | [Architecture](docs/ARCHITECTURE.md) |
| [Private title integration](docs/TITLE_INTEGRATION.md) | [Experimental host API](docs/HOST_API.md) |
| [Capabilities and limitations](docs/CAPABILITIES.md) | [Graphics, audio and X11](docs/HOST_AND_GRAPHICS.md) |
| [Development roadmap](docs/ROADMAP.md) | [Source provenance](docs/PROVENANCE.md) |
| [Release checklist](docs/RELEASE_CHECKLIST.md) | [Changelog](CHANGELOG.md) |

## Compatibility and validation

The test suite builds synthetic ELF/PRX fixtures, generated C++, native hosts, service tests and renderer comparisons. A passing regression suite is not proof of complete PSP hardware accuracy or commercial compatibility. Some graphics tests skip if the driver cannot create the required context; check the actual CTest output. See [capabilities](docs/CAPABILITIES.md) for what is modeled and what remains open. No supported-games list, physical GPU speed guarantee or stable binary SDK is claimed. A reported physical-device frontend startup failure remains unresolved.

## Contributing

Contributions should keep the generic runtime independent of game-specific addresses, fixtures, patches and assets. Prefer independently authored minimal reproductions and deterministic tests. See [contributing](CONTRIBUTING.md), [community conduct](CODE_OF_CONDUCT.md) and [security reporting](SECURITY.md).

## License and credits

The inherited framework retains the original PSPRecomp contributors' MIT notice; the existing `psprecomp` namespace, library and configuration names are preserved for source compatibility. See [LICENSE](LICENSE) and [provenance](docs/PROVENANCE.md). PSP_NativeMaker is developed by HodgkinsStudios. Optional FFmpeg/FFplay, system OpenGL and X11 are supplied by the host, not bundled here. This project is independent and is not affiliated with Sony or the PlayStation brand.

### Acknowledgments

Special thanks to the developers and contributors of both open-source projects used during PSP_NativeMaker's development:

- **[psprecomp](https://github.com/sp00nznet/psprecomp) — sp00nznet and contributors.** The original PSP static recompilation framework is the foundation of this project and a technical reference for the Allegrex recompilation architecture. The inherited copyright and license notice are retained in [LICENSE](LICENSE).
- **[PPSSPP](https://github.com/hrydgard/PPSSPP) — hrydgard and contributors.** An invaluable technical reference for PSP system behavior, hardware semantics, firmware interfaces, NIDs, data structures, graphics and other runtime compatibility research.

Both projects have contributed valuable knowledge to the development of PSP_NativeMaker. See [provenance and licensing](docs/PROVENANCE.md) for the distinction between inherited code, reference use and applicable license obligations. Neither acknowledgment implies upstream endorsement or affiliation.

### Optional native-only savedata

For controlled tests, create an empty dedicated directory outside the mounted disc, memory stick, build and session trees, then pass `--native-savedata-root DIR` to the profile runner. This activates the existing limited AUTOLOAD/AUTOSAVE backend; it is not a PSP save importer or a standard PSP memory-stick format. The native envelope is kept separate from guest files and the runner locks that root. Default behavior remains unchanged.
