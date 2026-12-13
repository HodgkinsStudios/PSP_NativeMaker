# Experimental host interface v1

`include/psp_nativemaker/host_api.h` defines a C11-compatible, versioned function table for a native title's host/presentation adapter. `native_session.hpp` provides the common C++ boot composition and `host_api.hpp` transfers an already started C++ session into an opaque C handle. The translated module is still statically compiled against the C++ runtime; this is **not** a stable generated-code ABI or a dynamically replaceable runtime DLL/SO. Recompile translated code when required. No game binaries or assets are included.

## Construction (C++20 title shim)

Use the generated module registry and the original decrypted image. Supply an isolated writable save root, optional read-only extracted disc and optional FFmpeg decoder. The `NativeSessionConfig` selects RAM, entry stack/priority and argument, with the existing defaults unchanged. Keep `allow_missing=false` unless performing explicit diagnostic work. No guest memory edits are necessary.

```cpp
using namespace psp_nativemaker;
auto session = std::make_unique<NativeSession>(config, generated_module);
auto report = session->link();
if (!report.installed) throw std::runtime_error("Import preflight failed");
session->start();
auto* handle = make_host_session(std::move(session));
const auto* api = nm_get_host_api(NM_HOST_ABI_V1, sizeof(nm_host_api_v1));
if (!api) throw std::runtime_error("Unsupported host ABI");
// Pass handle + api to the C/C++ presentation adapter; destroy exactly once.
```

The C++ descriptor contains the generated register function, original executable SHA-256 and load base. Identity, entry, RAM/stack bounds and import installation are checked before guest execution. See `tools/boot_probe.cpp` for actual registry linkage. `NativeSession` is noncopyable. Do not use exposed C++ diagnostic service pointers as an ABI contract.

## Host operations

Call sequentially on one host thread; no concurrent access to a session. Table version and exact structure size must match. Caller supplies initialized `nm_host_state_v1.struct_size`. Status codes distinguish invalid arguments, undersized buffers, runtime errors and terminal sessions. A successful `run` can yield budget, complete, deadlock or fault; inspect `state.result`. The bounded slice count is 1..10,000,000. `run` and input reject terminal sessions; a scheduler exception poisons the handle instead of allowing continued execution. Capture, state and error inspection remain available. `last_error` returns required bytes including NUL and safely truncates output; query immediately after a failing call. `destroy` releases ownership; never reuse a destroyed handle.

* `set_input`: PSP user button bits and 8-bit analog axes; center 128; invalid button bits rejected.
* `capture_rgba`: caller-owned 480x272, 4-byte RGBA buffer, minimum 522240 bytes; no guest-memory pointer escapes.
* `drain_pcm`: caller-owned signed 16-bit interleaved stereo at 44100 Hz. Capacity and result are frames, not samples or bytes; max is `Audio::history_frames`, currently defined in `audio.hpp`. Each stereo frame requires two int16 samples. Partial reads retain pending samples until consumed. Drain regularly to prevent bounded history loss; `state.audio_dropped_frames` exposes runtime history drops. No host playback or resampler is supplied by this API.
* `state`: guest clock, VBlanks, dropped audio frames, PC, v0 and result; no direct memory pointer, no guest patch operation.

## Evidence and remaining limits

A real generated synthetic relocated PRX runs in independent 32 and 64 MiB sessions; tests check version/size rejection, identity, independent framebuffers, audio/partial reads, result/terminal rejection and a C11 consumer linking the table. This establishes an experimental host contract for launchers and frontends, not production ABI stability. A generated-code interface, independent runtime replacement compatibility, ownership/threading review, portable host backends, paced display/input/audio and broader real-game integration remain open. No other commercial title was tested.

Scanout: `Display::capture_rgba(span)` writes caller-owned storage directly and the host table uses it without an intermediate full-frame allocation. Width, height, RGBA format and versioned table layout are unchanged; oversized caller buffer tails remain untouched. The old vector-returning API wraps the same scanout path. The optional X11 host uses the C table for input, state, scanout, PCM and execution after the C++ boot shim. See [host and graphics](HOST_AND_GRAPHICS.md); this does not establish stable generated-code ABI compatibility.

Optional message dialogs: the C++ NativeSession gains an optional host-driven message-dialog service; the v1 C function table and layout remain unchanged. The default launcher does not enable the service. A C++ host must explicitly enable it, present the request and submit an allowed user response; see UTILITY_MESSAGE_DIALOG.md. This new C++ service is not a stable generated-module or C host ABI extension.
