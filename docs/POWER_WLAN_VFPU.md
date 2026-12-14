# Experimental power callbacks, virtual WLAN and VFPU cross/determinant

These are generic PSP services and instruction lowering, independent of any commercial title. Hardware equivalence is not yet certified.

- Power registration manages 16 slots per firmware service. Registering an existing callback with a valid free slot or automatic slot queues the virtual power status on the scheduler. Both unregister spellings are supported. A host can publish power state with `Firmware::set_power_status`; no host battery/power state is disclosed. Deleted callbacks are pruned. Initial virtual status is 0x10e4; actual suspend/resume and hardware transitions remain unimplemented.
- WLAN uses the service's virtual address, not a host NIC. `sceWlanGetSwitchState` reflects the isolated bus's availability; `sceNetEtherStrton` parses six colon-separated hex octets. The native session default is offline. Explicit `--local-adhoc` in either boot or X11 host, or in run_native_title.py, creates a session-local bus. It does not establish host, internet, or cross-process multiplayer connectivity.
- VCRS produces the three cyclic products rather than a full cross product; VDET produces a scalar determinant. Forced source swizzles preserve the remaining prefix fields; destination mask/saturation and prefix consumption use existing context routines. These operations reuse current host floating point arithmetic and VFPU prefix helpers. PSP-specific rounding, NaN and denormal edge cases and nonstandard size encodings are not hardware-verified.

Asset-free coverage: callback scheduler notification/slot/error cases, network MAC parsing and offline/online behavior, synthetic ELF compiled and executed with VCRS/VDET, source swizzle/negation, mask, clamp, prefix reset. Existing tests remain intact. Consult CTest results in the integrating project's evidence.

## Nonblocking volatile memory

`sceKernelVolatileMemTryLock` and `sceKernelVolatileMemUnlock` (and corresponding `scePower` aliases) share one lock per firmware instance. Mode zero reserves the existing mapped 4 MiB region at `0x08400000`; valid optional output pointers receive the address and size. Contention and unlock underflow return errors. Blocking lock/wait scheduling, memory clearing on power transitions and real suspend/resume behavior are not implemented. Asset-free regression tests cover alias contention, mapped memory, independent instances, optional outputs and errors.
