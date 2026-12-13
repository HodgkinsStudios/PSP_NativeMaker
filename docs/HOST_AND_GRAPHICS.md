# Experimental host, graphics and audio

The headless diagnostic is available without a window. To build the optional X11 host, install `libx11-dev`, then pass `--x11` to the title builder. Run the corresponding profile with `--window` (a new `--session` is required). The window is keyboard-only and preserves the PSP aspect ratio. It requires X11 or a compatible XWayland session and TrueColor. The X11 window sets the embedded PSP_NativeMaker project icon (64 × 64). Runtime initialization can fail before a window appears; startup-phase messages on stderr identify argument validation, initialization, import preflight, guest startup, window creation, audio setup and initial framebuffer failures. Retain stderr and the trace. Test default software mode first. Optional audio needs a trusted separately installed FFplay executable (`--audio-player /usr/bin/ffplay`); optional media services require `--media-modules --decoder /usr/bin/ffmpeg`. The host PCM transport may drop frames; a timed-out normal drain is reported as a sink failure even if the player exits successfully. delivery to the speaker is not verified by pipe counters.

| Keyboard | Guest input |
|---|---|
| W/A/S/D | Analog axes |
| Arrow keys | D-pad |
| I/J/K/L | Triangle/Square/Cross/Circle |
| Q/E | L/R |
| Enter/Backspace | Start/Select |
| F10 | Quit |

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

Physical integrated graphics, sustained frame rate, gamepad support, audible playback and full-game compatibility are open. GL tests can skip when the context is unavailable. Use `LIBGL_ALWAYS_SOFTWARE=1` for Mesa software GL comparisons only; this is distinct from the runtime's default software GE. Avoid substituting a system library from another distribution. A missing symbol or GL initialization error should be reported with OS/driver and options, not masked.
