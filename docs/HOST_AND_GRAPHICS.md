# Experimental host, graphics and audio

The headless diagnostic is available without a window. To build the optional X11 host, install `libx11-dev`, then pass `--x11` to the title builder. Run the corresponding profile with `--window` (a new `--session` is required). The window is keyboard-only and preserves the PSP aspect ratio. It requires X11 or a compatible XWayland session and TrueColor. The X11 window sets the embedded PSP_NativeMaker project icon (64 × 64). Runtime initialization can fail before a window appears; startup-phase messages on stderr identify argument validation, initialization, import preflight, guest startup, window creation, audio setup and initial framebuffer failures. Retain stderr and the trace. The window host records `window_progress`, `window_threads` and `window_thread` lines at startup, every five host seconds when it can reach a dispatch boundary, and at exit. Compare `guest_us`, `wall_us`, `vblanks`, `presentations`, `frame_fnv64` (diagnostic FNV-1a fingerprint, not a cryptographic hash), `run_host_us`, `present_host_us`, `focused`, `buttons`, `input_changes`, and `keymap_queries`. A static splash with advancing guest time is not evidence of deadlock; a missing heartbeat can indicate a long-running host call, not necessarily deadlock. The keyboard is sampled from X11 on focus/key/mapping changes rather than synchronously querying at every batch; focus loss supplies neutral PSP input. Test default software mode first. Optional audio needs a trusted separately installed FFplay executable (`--audio-player /usr/bin/ffplay`); optional media services require `--media-modules --decoder /usr/bin/ffmpeg`. The host PCM transport may drop frames; a timed-out normal drain is reported as a sink failure even if the player exits successfully. Delivery to the speaker is not verified by pipe counters.

| Keyboard | Guest input |
|---|---|
| W/A/S/D | Analog axes |
| Arrow keys | D-pad |
| I/J/K/L | Triangle/Square/Cross/Circle |
| Q/E | L/R |
| Enter/Backspace | Start/Select |
| F10 | Quit |

By default the runner creates an isolated writable `session/ms0`. Select an existing dedicated memory-stick directory explicitly with `--ms0 /path/to/private/ms0` to reuse guest-created saves across runs. The runner rejects overlap with its source/profile/input/disc/session trees and holds a nonblocking POSIX exclusive directory lock for the duration of the native process. Do not share the directory with noncooperating processes or edit it while a title is running. This option provides persistence, not a claim that any title has successfully saved.

For the separate experimental native-only save envelope, use `--native-savedata-root /path/to/private/native-save` with an existing dedicated directory disjoint from the memory stick and other protected trees. Only AUTOLOAD/AUTOSAVE are modeled; list selection and original PSP save formats are unsupported.

Software GE is default. All flags below are explicit experiments, not speed promises. Use `tools/run_native_title.py --help` for exact options and validation. Compare identical workload/guest timing against the software model and keep all unsupported-state fallbacks enabled.

| Flag | Dependencies / scope |
|---|---|
| `--early-depth` | Software depth rejection on eligible draws |
| `--texture-cache` | Exact-byte decoded texture cache |
| `--gl-compute` | Linux EGL/OpenGL 4.3 compute; synchronous guest visibility |
| `--gl-batch` | Requires compute; compatible event-local batching |
| `--gl-resident` | Requires batch; event-local target reuse |
| `--gl-multistate` | Requires resident; ordered multistate groups |
| `--gl-hardware` | Requires compute; conventional raster plus fallback |
| `--gl-canonical` | Requires compute; canonical EDRAM storage/draw groups |
| `--gl-canonical-adaptive` | Requires canonical; conservative cold cost policy |
| `--gl-canonical-ram-clut` | Requires canonical; validated RAM-only CLUT batching |

Optional software row-worker environment settings (all off by default): `NATIVEMAKER_RASTER_WORKERS=2|3|4` for eligible untextured triangles, `NATIVEMAKER_TEXTURED_RASTER_WORKERS=2|3|4` for eligible textured triangles and sprites, and `NATIVEMAKER_RASTER_PERSISTENT_WORKERS=1` to reuse worker threads when a worker count is enabled. See [GE optimization](GE_RASTER_OPTIMIZATION.md) for eligibility and fallback rules.

Physical integrated graphics, sustained frame rate, gamepad support, audible playback and full-game compatibility are open. GL tests can skip when the context is unavailable. Use `LIBGL_ALWAYS_SOFTWARE=1` for Mesa software GL comparisons only; this is distinct from the runtime's default software GE. Avoid substituting a system library from another distribution. A missing symbol or GL initialization error should be reported with OS/driver and options, not masked.

### Matrix reset and sparse uploads
GE matrix cells model zero reset values and remain unchanged until guest commands replace them. The written mask is useful diagnostic provenance but is not an initialization prerequisite for using these values. The supplied behavioral reference models zero-reset world, view, projection, texture-generation and bone matrices. For the independent software transform path, use actual stored values with the existing homogeneous clipping and vertex/texture checks. Do not invent identity values, coerce nonfinite data or bypass a draw; nonfinite matrices still raise a diagnostic fault. Physical reset values and degenerate projection/texture cases require hardware verification. Synthetic regressions cover sparse-vs-full uploads, reset-determined clipped/degenerate geometry, and nonfinite world/bone faults. The boot probe's service trace can print actual final matrix update masks, cursors and raw float bits.
