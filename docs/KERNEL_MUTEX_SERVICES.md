# NM079 — ordinary PSP kernel mutexes

Eight experimental `ThreadManForUser` APIs are implemented in the instance-owned scheduler. These use the shared UID source and actual guest thread state, not host mutexes or success-only stubs. The supplied [PPSSPP](https://github.com/hrydgard/PPSSPP) reference was consulted for function identities, status layout and expected error/lifecycle semantics; this is an independent implementation, not a hardware-validated port.

| NID | Function |
|---|---|
| B7D098C6 | sceKernelCreateMutex |
| F8170FBE | sceKernelDeleteMutex |
| B011B11F | sceKernelLockMutex |
| 5BF4DD27 | sceKernelLockMutexCB |
| 0DDCD2C9 | sceKernelTryLockMutex |
| 6B30100F | sceKernelUnlockMutex |
| 87D9223C | sceKernelCancelMutex |
| A9C2CB9A | sceKernelReferMutexStatus |

Creation accepts bounded names, FIFO/priority (0x100) and recursive (0x200) attributes, nonnegative initial count (at most one without recursion), and null or size-4 options. Owner is the creating thread for a nonzero initial count. Lock counts must be positive signed 32-bit values, with recursive overflow and unlock underflow rejected. TryLock never blocks. Ordinary and callback-aware Lock can block the actual scheduled native continuation; interrupt and dispatch-suspended lock calls are rejected. Timeouts are guest-clock deadlines with remaining time written on completion. At a scheduler boundary the selected eligible waiter acquires ownership before resuming. FIFO or priority ordering applies among eligible waiters; callback-paused waits follow the inherited scheduler rules. Thread completion/termination releases owned mutexes. Cancellation with nonpositive count unlocks, positive count transfers ownership to the caller, wakes existing waiters with WAIT_CANCEL and returns the optional waiter count. Delete wakes waiting continuations with WAIT_DELETE. Invalid count or invalid cancellation output does not change state.

Status records are little-endian, 56 bytes: size, name[32], attributes, initial count, current count, owner UID (-1 if unowned), waiting thread count. Caller-supplied size uses the existing bounded partial-write convention. Object type 12 is included in existing ThreadMan UID enumeration, and blocked mutex threads report wait type 13. No title checks, generated-code ABI changes, interpreter or JIT fallback. Existing C presentation ABI v1 is unchanged.

## Verification and limits

`nativemaker_mutex_tests` executes a real generated synthetic PSP PRX LockMutex call and verifies that its thread blocks and resumes after owner unlock. Additional cases check recursive/nonrecursive count handling, wrong-owner unlock, timeout, cancellation and deletion, FIFO versus priority handoff, owner exit, callback cancellation, bounded status records and invalid cancellation arguments. The first test attempt advanced virtual time too far before waking the owner; changing the fixture to detect actual Waiting state fixed that test. No runtime workaround was introduced. All 61 final Release suites passed.

This is ordinary mutex support only, not lightweight mutexes, priority inheritance, exact PSP interrupt/preemption/timing behavior or exhaustive error-code compatibility. Guest callback-paused wait ordering, simultaneous timeout/unlock ordering, suspension combinations and nonstandard attributes/options still require reference/hardware testing. Pools, alarms and virtual timers remain missing. No new general hardware accuracy or performance milestone is claimed.

For project-wide acknowledgments of [psprecomp](https://github.com/sp00nznet/psprecomp) and [PPSSPP](https://github.com/hrydgard/PPSSPP), including their distinct roles, see [Provenance and licensing](PROVENANCE.md).
