# NM078 — RTC and synchronization services

The runtime now registers 28 additional experimental HLE imports. All are generic; no title checks, success-only placeholders, guest-memory patches or interpreter fallback. The supplied [PPSSPP](https://github.com/hrydgard/PPSSPP) reference was used to identify NIDs, PSP date layout, synchronization status layouts and cancellation semantics; implementation is independent and no emulator implementation was merged. All hardware error codes and ordering remain provisional.

## RTC (24 imports)

`install_firmware()` installs RTC against the same instance-owned `VirtualClock` and explicit `FirmwareConfig` time origin. This is a deterministic emulated clock, not the host's wall clock or a real PSP RTC battery. The proleptic Gregorian calendar spans 0001-01-01 to 9999-12-31, with microsecond ticks since 0001-01-01; Unix epoch tick is 62135596800000000. Local conversion uses configured timezone minutes plus an explicit one-hour daylight offset, not a regional DST database. RTC observes the clock across all virtual scheduler advances. No host timezone/time APIs are used. Date structure: six little-endian 16-bit values (year, month, day, hour, minute, second), then 32-bit microseconds; tick buffer is eight bytes, 4-byte alignment. Source values are read before writing output, including in-place conversion. Calendar bounds, pointer checks and invalid date checks prevent malformed writes.

| NID | Function |
|---|---|
| C41C2853 | sceRtcGetTickResolution |
| 3F7AD767 | sceRtcGetCurrentTick |
| 4CFA57B0 | sceRtcGetCurrentClock |
| E7C27D1B | sceRtcGetCurrentClockLocalTime |
| 34885E0D | sceRtcConvertUtcToLocalTime |
| 779242A2 | sceRtcConvertLocalTimeToUTC |
| 42307A17 | sceRtcIsLeapYear |
| 05EF322C | sceRtcGetDaysInMonth |
| 57726BC1 | sceRtcGetDayOfWeek |
| 4B1B5E82 | sceRtcCheckValid |
| 7ED29E40 | sceRtcSetTick |
| 6FF40ACC | sceRtcGetTick |
| 9ED0AE87 | sceRtcCompareTick |
| 44F45E05 | sceRtcTickAddTicks |
| 26D25A5D | sceRtcTickAddMicroseconds |
| F2A4AFE5 | sceRtcTickAddSeconds |
| E6605BCA | sceRtcTickAddMinutes |
| 26D7A24A | sceRtcTickAddHours |
| E51B4B7A | sceRtcTickAddDays |
| CF3A2CA8 | sceRtcTickAddWeeks |
| 3A807CC8 | sceRtcSetTime_t |
| 27C4594C | sceRtcGetTime_t |
| 1909C99B | sceRtcSetTime64_t |
| E1C93E47 | sceRtcGetTime64_t |

Fixed tick arithmetic uses unsigned modulo 2^64, including two's-complement negative deltas; 64-bit argument pairs are read from a2/a3 per PSP ABI. The 32-bit Unix subset uses unsigned seconds, rejecting out-of-range writes; 64-bit Unix conversion uses signed seconds and calendar bounds. Timezone conversion is bounded to calendar range. CheckValid returns per-field errors -1..-7. Unverified: exact hardware behavior for invalid addresses, extreme ticks, timing and negative epoch conversion. Month/year additions, DOS/FILETIME, format/parse, RTC alarms, network clock and accumulated-time variants are deliberately not registered. The guest has no RTC set-current-time operation here. NativeSession defaults remain the same; existing host v1 ABI unchanged.

## Semaphore and event flags (4 imports)

| NID | Function |
|---|---|
| BC6FEBC5 | sceKernelReferSemaStatus |
| 8FFDF9A2 | sceKernelCancelSema |
| A66B0120 | sceKernelReferEventFlagStatus |
| CD203292 | sceKernelCancelEventFlag |

Existing SyncObjects now retain initial value and bounded 32-byte name (31 chars + NUL) at creation. Status calls serialize little-endian records (semaphore 56 bytes; event 52 bytes), returning size, name, attributes, initial/current value, max count (semaphore) and actual live waiter count. Reuses the existing scheduler status convention: caller size 4..record size, partial writes bounded, invalid size rejected. Cancellation replaces the semaphore count (negative requests initial count) or event pattern, then completes existing waits with 0x800201a9, returns optional waiter count, updates remaining timeout and returns the reset event pattern to event waiters. Waiters are counted both when blocked and when paused in a callback continuation. Suspended threads remain suspended until resumed; active callback caller contexts are updated without overwriting the running callback result. Invalid cancellation pointer or semaphore count cannot mutate state. Core wait behavior is unchanged for existing normal calls. Scheduler and SyncObjects C++ changes require rebuilding runtime clients; no stable generated-module ABI claim.

## Evidence and remaining work

`nativemaker_rtc_tests` invokes all 24 RTC services, verifies epoch/calendar limits, independent sessions, per-field error and no-write checks, timezone/daylight and signed/wide arithmetic, and executes actual generated PRX GetTick. `nativemaker_sync_cancel_tests` checks status serialization, waiter count and invalid requests, real generated PRX CancelSema, suspended waiter resumption, event cancellation, timeout and cancellation during a callback. These tests validate the modeled semantics, not PSP hardware timing or all ABI edge cases. No new graphics optimization or frontend changes. Mutexes, pools, timers, remaining module lifecycle, network/utility services, raw disc metadata, audio/media and stable SDK/ABI remain open.

For project-wide acknowledgments of [psprecomp](https://github.com/sp00nznet/psprecomp) and [PPSSPP](https://github.com/hrydgard/PPSSPP), including their distinct roles, see [Provenance and licensing](PROVENANCE.md).
