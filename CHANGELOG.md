# Changelog

All entries under Unreleased describe development changes that have not been assigned a new release version.

## Unreleased — generic runtime compatibility

- Lower Allegrex VFPU VSGN in static AOT, including forced target zero constants with abs/negate, source prefix lane behavior, signed NaN and zero/subnormal result semantics, destination saturation and masking, prefix consumption. Add independent synthetic pair/quad native fixture. Physical PSP exact arithmetic edge cases remain unverified.

- Treat zero-reset GE matrix cells as real persistent values, not invalid until every slot has been uploaded. Preserve nonfinite validation, clipping, vertex and workload checks. Compare sparse writes against full uploads in the synthetic renderer, test zero transforms and zero bones, and retain explicit nonfinite rejection. Add optional final matrix masks/values to diagnostic service trace. Physical PSP reset/timing details remain unverified.

- Discover fixed-address GNU/MIPS procedure entry points from valid non-loaded .pdr records, even in stripped ET_EXEC files. Validate descriptor bounds, record stride, register fields and executable address; no PRX relocation guesses. Expand synthetic static AOT fixture to execute a metadata-only indirect leaf thunk.

- Implement partition-owned buffered message pipes, including create/delete/cancel/status and nonblocking FULL/ASAP send/receive with actual FIFO bytes, wraparound and UID enumeration. Blocking peer waits and callback variants remain unimplemented; physical firmware edge cases remain unverified.
- Parse legacy 8-byte and modern 16-byte GE list argument descriptors, validate mapped signal stack and null context, track active-list stack ownership. Preserve the two hardware CALL register slots and explicit unsupported behavior for SIGNAL subroutines and non-null context save/restore. Add synthetic fixture coverage.

- Fixed-address ELF automatic analysis uses consistent mapped executable sections when available, distinguishes read-only data in executable load segments, and discovers static aligned code pointers in allocated non-instruction sections. Retain segment and PRX relocation fallbacks; malformed or stripped section tables are not treated as authoritative.
- Lower Allegrex MADD/MADDU/MSUB/MSUBU to signed or unsigned 32x32 products with modulo-2^64 HI:LO accumulation. Native synthetic AOT fixture covers fixed-ELF computed jumps, signed/unsigned products, wraparound and authentic register/memory results.

- Add session-local impose OSD language and confirmation button mode, initialized from firmware configuration but independent of system parameters. Validate both setter values and optional output pointers before committing. Add native firmware fixture checks. Physical PSP exact invalid-argument and pointer behavior remains unverified.

- Assign unique module UIDs at successful ELF/PRX mapping; use them for dynamic load identity, segment address lookup and scheduler thread-owner metadata. Add module address/current ID imports and synthetic multi-module, boundary, lifecycle and inheritance tests. Exact firmware allocation padding, aliased addresses and native lifecycle thread ownership remain unverified.

- Model per-instance compiled SDK and compiler version metadata, including original, 3.70 and 3.80/3.90 setter NIDs and the SDK getter. Store exact guest values and test roundtrip, zero and runtime isolation. Version-dependent kernel policies and physical firmware edge cases are not yet modeled.

- Optional persistent virtual memory-stick directories via `--ms0`, with protected-path validation, an exclusive advisory directory lock and isolated per-session storage by default.
- Optional synchronous 2–4 host row workers for eligible large textured triangles and ordinary/projective sprites; validated source and target spans, serial fallback and exact modeled VRAM/observer differential tests.

- Optional synchronous renderer-owned persistent row workers, with bounded thread reuse, exact coverage, current host FP environment and exception joining. No change to serial or transient defaults.

- Connect the existing native-only AUTOLOAD/AUTOSAVE service to explicitly selected dedicated storage in the common native session and both probes. The profile runner validates and locks the separate root; no PSP save-format compatibility is claimed.

- X11 host logs a startup, periodic (five host seconds) and exit progress snapshot with guest/host time, PC, vblanks, actual presentations, frame fingerprint, input/focus, host dispatch and presentation timing, and read-only guest thread waits. Avoid synchronous keyboard queries when no key/focus/mapping event occurred; keep neutral input when unfocused and resynchronize on focus or mapping changes. No guest code or C host ABI changes.

- Preserve HLE diagnostic observer, software raster row-worker and local networking captures on older Clang compilers; make the X11 smoke test robust to virtual-display wrapper output redirection without dropping startup or error checks.

- Sandbox-confined file remove, empty-directory removal, and same-directory no-overwrite rename on Linux. Reject special files, symlinks, traversal and read-only mounts. Cross-directory rename and exact PSP timings are not modeled.
- ATRAC channel and nominal bitrate queries, plus transactional same-codec replacement of an allocated ATRAC context. Streaming loop/trailer semantics remain unsupported.

- Experimental per-instance nonblocking volatile-memory lock and unlock, returning the existing reserved 4 MiB region. Blocking wait and physical PSP power-transition behavior are not yet implemented.

- Implement POSIX-backed `sceIoGetstat` with bounded guest output, sandboxed exact/folded path lookup, UMD LBN metadata, raw extent bounds, 64-bit size and preserved private words. Add device/error regressions. Host creation time remains approximated by ctime.
- Link native host tooling with pthread for opt-in raster workers.

- Accept a null thread-start argument block as empty while rejecting negative lengths and invalid non-null spans. Added guest-worker and ABI regressions.
- Optional 2–4 host raster row workers for large, untextured, unobserved direct-target triangles. Preserve primitive order and all fragment arithmetic. Serial remains the default. Added complex color/depth/stencil/observer differential tests.

- Avoid unused triangle texture and zero secondary interpolation; specialize simple unobserved direct color/depth triangles, with exact differential depth/mask/observer tests. Expanded opt-in GE diagnostics.

- Exact scalar GE triangle scanline interval narrowing and clamped channel rounding; retained reference path and differential tests.
- Opt-in large-draw diagnostic trace (`NATIVEMAKER_TRACE_LARGE_DRAWS=1`).

- Per-instance power callback slots and scheduler delivery of initial and host-updated virtual power state.
- Virtual WLAN identity/switch state and strict MAC text decoding; optional isolated local ad-hoc bus for native sessions, disabled by default.
- Static lowering of Allegrex VCRS and VDET including implicit source swizzles and destination prefix handling; new generated native fixture.

- Preserve case-variant UMD directory entries and their separate extents; exact-case lookup precedes unambiguous folded lookup.
- Optional validated original-sector extent sidecar for extracted UMDs, including raw module source reads.
- Per-instance developer GPIO output latch and configurable debug input switches.
- Experimental bounded per-draw texture snapshot for render-target feedback in software GE; excludes accelerated batching/cache paths.
- Asset-free filesystem, GPIO and graphics regression cases. See [runtime compatibility notes](docs/DISC_LAYOUT_AND_FEEDBACK.md).

## 0.1.0 — initial developer-preview source baseline

- Reusable static AOT core, ELF/PRX analysis, import audit and C++ generation.
- Native session composition with experimental scheduler and PSP service subsets.
- Asset-free synthetic integration fixtures and regression tests for native execution, system services and graphics.
- Optional X11 host, media subprocess adapter, software GE and explicit experimental OpenGL paths.
- Hash-bound private build/run tools, logical partition mode and deterministic profile-to-optimization planner.
- Report a timed-out host PCM drain as a failed sink; retain bounded nonblocking queue behavior.
- Project branding in the README and embedded X11 window icon; explicit startup-phase diagnostics.
- Public source-only distribution, developer documentation, example, CI and draft pre-release automation.

### Known limitations

Incomplete instruction/API/graphics/media semantics; experimental host ABI; Linux-focused verification; no universal game compatibility, stable SDK, physical GPU or full-speed certification. See [capabilities](docs/CAPABILITIES.md). No commercial assets or generated commercial code are included.

### Incremental regression infrastructure (local development candidate)
- Split translator link dependencies from execution-only runtime; reuse common object compilation and preserve static archive names and public ABI.
- Optional ccache and Ninja compile pool; resource-aware staged build helper.
- Same-path verified generic regression cache snapshot/restore and synthetic invalidation test. No existing regression tests removed.
