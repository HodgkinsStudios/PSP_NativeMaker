# Capabilities and limitations — 0.1.0 preview

The following is a qualitative implementation map, not a percentage of PSP hardware accuracy. Synthetic tests establish only their covered behavior. Registration of a NID is not a guarantee that all arguments, errors or timing semantics are correct.

## Subsystem coverage

| Subsystem | Implemented / demonstrated subsets | Outstanding |
|---|---|---|
| CPU and AOT | Static C++ dispatch, ELF/PRX, branch/delay-slot and register/memory helpers, VFPU/FPU subsets including VCRS/VDET | Opcode, exception, VFPU/FPU precision and relocation breadth; hardware differential evidence |
| Memory and kernel | Partition allocation, virtual time, scheduler, callbacks, interrupts, semaphores/events, ordinary mutex/FPL, null thread-start argument handling, nonblocking volatile-memory lock/unlock | Accurate cycle/priority/wait timing, blocking volatile-memory lock, lightweight mutexes, pools, timers, mailboxes, TLS, memory model |
| Module loading | Native catalogs and import/export/link/lifecycle subsets | Full relocation and discovery, module self-stop/unload and lifetime semantics |
| Storage | Mounted device roots, bounded sync/async I/O, virtual UMD extents with optional original-sector sidecars, bounded stat, mount-confined remove/rmdir/rename, optional persistent memory-stick and native-only AUTOLOAD/AUTOSAVE storage | Full ISO/LBA mapping, cross-directory rename, PSP metadata/timing and full save compatibility |
| Graphics | Software GE, textures/CLUT/mips, lines, sprites, transformed geometry, experimental compute and hardware raster, bounded texture feedback snapshots, opt-in textured/untextured row workers and persistent worker reuse | Full command coverage, rounding/AA, swizzled compression, coherent feedback, physical GPU performance |
| Display and input | LCD scanout, optional X11 window and event-driven keyboard refresh, progress/thread diagnostics | Gamepad, remapping, fullscreen, frame pacing, physical input validation |
| Audio and media | PCM, SAS/ATRAC/MPEG subsets; ATRAC context replacement, channel/bitrate queries, optional separately installed decoder/player | Complete streaming and loop semantics, A/V synchronization, audible output/latency |
| Firmware and networking | RTC/settings/utility dialogs/OSK, virtual power callbacks/GPIO/WLAN, isolated opt-in local network models | Broader API/device support, power transitions and real PSP network interoperability, utility behavior |
| SDK and tools | Hash-bound profile build/run, C host table v1, profiling/diagnostics | Stable ABI, portable SDK, multi-instance safety, wider developer validation |

The project does not ship a universal commercial title launcher, game database, decryption, emulator fallback or commercial data. Linux is the initial target; physical GPU, audio, complete game progression, original PSP save compatibility and sustained real-time performance remain unverified. A physical-device startup failure has been reported; the cause is not established. Software-mode, bounded diagnostics and exact logs are useful for isolating failures.

## Detailed service contracts

- [Ordinary mutexes](KERNEL_MUTEX_SERVICES.md)
- [Fixed memory pools](KERNEL_FPL_SERVICES.md)
- [RTC and synchronization services](RTC_SYNC_SERVICES.md)
- [Utility message dialogs](UTILITY_MESSAGE_DIALOG.md)

- [Disc layout, file status and mutations, feedback](DISC_LAYOUT_AND_FEEDBACK.md)
- [Power, WLAN and VFPU](POWER_WLAN_VFPU.md)
- [Software GE optimization](GE_RASTER_OPTIMIZATION.md)
- [ATRAC services](ATRAC_SERVICES.md)

### Native-only savedata integration

Common native sessions now support an explicit dedicated savedata backend through `NativeSessionConfig::native_savedata_root` or the `--native-savedata-root` option in both native probes and the profile runner. This remains opt-in; it supports the existing AUTOLOAD/AUTOSAVE subset, not PSP encrypted savedata, standard memory-stick save directories, accessories, list selection or interactive save dialogs. The runner rejects overlapping input/media/session paths and takes an exclusive advisory directory lock for cooperating launchers. The native envelope lives outside guest-mounted storage. No automatic migration of original saves or guest state is attempted. Diagnostic service tracing reports bounded numeric savedata parameter sizes/modes and results without dumping payload or keys. See the savedata fixture for a two-session save/load and rejected-root regression.
