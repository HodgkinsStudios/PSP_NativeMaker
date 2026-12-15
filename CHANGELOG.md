# Changelog

## Unreleased — generic runtime compatibility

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
