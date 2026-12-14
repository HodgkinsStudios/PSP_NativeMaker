# Capabilities and limitations — 0.1.0 preview

The following is a qualitative implementation map, not a percentage of PSP hardware accuracy. Synthetic tests establish only their covered behavior. Registration of a NID is not a guarantee that all arguments, errors or timing semantics are correct.

| Subsystem | Implemented / demonstrated subsets | Outstanding |
|---|---|---|
| CPU and AOT | Static C++ dispatch, ELF/PRX, branch/delay-slot and register/memory helpers, VFPU/FPU subsets including VCRS/VDET | Opcode, exception, VFPU/FPU precision and relocation breadth; hardware differential evidence |
| Memory and kernel | Partition allocation, virtual time, scheduler, callbacks, interrupts, semaphores/events, ordinary mutex/FPL, null thread-start argument handling, nonblocking volatile-memory lock/unlock | Accurate cycle/priority/wait timing, blocking volatile-memory lock, lightweight mutexes, pools, timers, mailboxes, TLS, memory model |
| Module loading | Native catalogs and import/export/link/lifecycle subsets | Full relocation and discovery, module self-stop/unload and lifetime semantics |
| Storage | Mounted device roots, bounded sync/async I/O, virtual UMD extents with optional original-sector sidecars, bounded stat, mount-confined remove/rmdir/rename, experimental savedata | Full ISO/LBA mapping, cross-directory rename, PSP metadata/timing and full save compatibility |
| Graphics | Software GE, textures/CLUT/mips, lines, sprites, transformed geometry, experimental compute and hardware raster, bounded texture feedback snapshots and opt-in row workers | Full command coverage, rounding/AA, swizzled compression, coherent feedback, physical GPU performance |
| Display and input | LCD scanout, optional X11 window and keyboard | Gamepad, remapping, fullscreen, frame pacing, physical input validation |
| Audio and media | PCM, SAS/ATRAC/MPEG subsets; ATRAC context replacement, channel/bitrate queries, optional separately installed decoder/player | Complete streaming and loop semantics, A/V synchronization, audible output/latency |
| Firmware and networking | RTC/settings/utility dialogs/OSK, virtual power callbacks/GPIO/WLAN, isolated opt-in local network models | Broader API/device support, power transitions and real PSP network interoperability, utility behavior |
| SDK and tools | Hash-bound profile build/run, C host table v1, profiling/diagnostics | Stable ABI, portable SDK, multi-instance safety, wider developer validation |

The project does not ship a universal commercial title launcher, game database, decryption, emulator fallback or commercial data. Linux is the initial target; physical GPU, audio, complete game progression, save/load and sustained real-time performance remain unverified. A physical-device startup failure has been reported; the cause is not established. Software-mode, bounded diagnostics and exact logs are useful for isolating failures.

## Detailed service contracts

- [Ordinary mutexes](KERNEL_MUTEX_SERVICES.md)
- [Fixed memory pools](KERNEL_FPL_SERVICES.md)
- [RTC and synchronization services](RTC_SYNC_SERVICES.md)
- [Utility message dialogs](UTILITY_MESSAGE_DIALOG.md)

- [Disc layout, file status and mutations, feedback](DISC_LAYOUT_AND_FEEDBACK.md)
- [Power, WLAN and VFPU](POWER_WLAN_VFPU.md)
- [Software GE optimization](GE_RASTER_OPTIMIZATION.md)
- [ATRAC services](ATRAC_SERVICES.md)
