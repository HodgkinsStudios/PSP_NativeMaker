# NM080 — fixed-length kernel memory pools (FPL)

Independent generic runtime implementation based on public API/ABI identification in supplied [PPSSPP](https://github.com/hrydgard/PPSSPP) `Core/HLE/sceKernelMemory.cpp` and `sceKernelMemory.h`; no reference implementation merged. NativeMaker scheduler owns pool state; pool backing is a tagged allocation in the existing user partition. There is no game-specific behavior.

| NID | Service | Modeled behavior |
|---|---|---|
| C07BB470 | sceKernelCreateFpl | Bounded name, partition 2, low/high and FIFO/priority attributes, count/stride overflow checks, optional 8-byte alignment options; allocate shared UID and backing |
| ED1410E0 | sceKernelDeleteFpl | Release partition backing and wake waiting threads with deletion error |
| 623AE665 | sceKernelTryAllocateFpl | Return a real guest block address or allocation failure without waiting |
| D979E9BF | sceKernelAllocateFpl | Allocate or suspend native thread with optional guest timeout |
| E7282CB6 | sceKernelAllocateFplCB | Callback-aware version; genuine continuation and cancellation |
| F6414A71 | sceKernelFreeFpl | Validate exact live block, reject interior/double free, return block to pool |
| A8AA591F | sceKernelCancelFpl | Cancel blocked allocations, optional live waiter count |
| D8199E4C | sceKernelReferFplStatus | Bounded 56-byte little-endian status (name, attr, block size/count/free/waiting) |

All eight are PARTIAL: genuine functionality with targeted synthetic tests, including an AOT-translated PRX importing the blocking allocation. Pool block storage is real guest memory; per-pool bitmap and `BlockOwner::FixedPool` prevent cross-owner release by partition calls. UID type 6 and wait type 7 are represented in diagnostics. Pools are independent of individual allocating thread lifetimes. Low/high backing placement uses the existing partition's 256-byte allocation granule; individual block stride is aligned, default 4 bytes. The supported alignment option is a power of two. This is not a claim of exact PSP allocator overhead/layout, alias free behavior, partition IDs beyond 2, attribute/error precedence, timeout rounding or hardware wait/callback scheduling. Host allocation failure paths and complex multi-object wait ordering need more stress tests. No interpreter, JIT, artificial clock or guest readiness patches.

`nativemaker_fpl_tests` covers create/delete, invalid sizes/attr/partition/options/output, high alignment, two distinct guest blocks, data storage, exhaustion, double/interior free, reuse, status serialization, UID enumeration, backing reclamation, native blocking/wake, timeout, cancel/delete wake results, two-waiter FIFO vs priority and callback-aware cancellation. Real hardware comparison remains open. The new runtime C++ state requires rebuilding clients; no stable generated-module ABI is claimed. Existing C host table unchanged.

For project-wide acknowledgments of [psprecomp](https://github.com/sp00nznet/psprecomp) and [PPSSPP](https://github.com/hrydgard/PPSSPP), including their distinct roles, see [Provenance and licensing](PROVENANCE.md).
