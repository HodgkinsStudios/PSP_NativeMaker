#include "psprecomp/runtime.hpp"
#include "psprecomp/common.hpp"
#include "psprecomp/scheduled_profile.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace psprecomp {

// See Runtime::invoke_chained_direct(). Diagnostics deliberately make this
// sticky: once instrumentation has been requested, correctness matters more
// than returning to the production fast path later in the process.
bool g_runtime_chain_observers_active = false;
std::uint64_t g_runtime_starvation_interval_fast = 0u;
std::uint64_t g_runtime_thread_switch_generation_fast = 0u;

namespace {
using RuntimePostImportHook = void (*)(Runtime &, AllegrexContext &);
RuntimePostImportHook g_post_import_hook = nullptr;
std::int32_t g_runtime_thread_uid = -1;
std::array<char, 64> g_runtime_thread_name{};
std::uint32_t g_runtime_dispatch_pc = 0u;
RuntimeHeartbeatHook g_heartbeat_hook = nullptr;
std::uint64_t g_heartbeat_interval = 0u;
RuntimeStarvationHook g_starvation_hook = nullptr;
std::uint64_t g_starvation_interval = 0u;
RuntimePreDispatchHook g_pre_dispatch_hook = nullptr;
RuntimePostDispatchHook g_post_dispatch_hook = nullptr;
RuntimePreChainedCallHook g_pre_chained_call_hook = nullptr;
RuntimePostChainedCallHook g_post_chained_call_hook = nullptr;
}

// Execution counter for a handful of guest addresses, armed by
// PSPRECOMP_COUNT_PC as a comma-separated list.
//
// Answering "is this routine ever reached?" needed an instrument that costs
// nothing: the existing chain tracer pushes a frame on every chained call and
// perturbed the run enough that it died before reaching the window under
// investigation.  This is a linear scan over at most eight addresses, and it
// covers both entry paths -- the outer dispatch loop and invoke_chained_call --
// because a routine reached only through chaining never appears in the outer
// dispatch profile.
namespace {
constexpr std::size_t kMaxCountedPcs = 8u;
std::array<std::uint32_t, kMaxCountedPcs> g_counted_pcs{};
std::array<std::uint64_t, kMaxCountedPcs> g_counted_pc_hits{};
std::size_t g_counted_pc_size = 0u;
bool g_counted_pcs_loaded = false;

void load_counted_pcs() {
    if (g_counted_pcs_loaded) return;
    g_counted_pcs_loaded = true;
    const char *text = std::getenv("PSPRECOMP_COUNT_PC");
    if (text == nullptr || *text == '\0') return;
    const std::string list(text);
    std::size_t begin = 0u;
    while (begin < list.size() && g_counted_pc_size < kMaxCountedPcs) {
        const std::size_t comma = list.find(',', begin);
        const std::string item = list.substr(begin, comma == std::string::npos ? std::string::npos : comma - begin);
        char *end = nullptr;
        const unsigned long value = std::strtoul(item.c_str(), &end, 0);
        if (end != item.c_str() && *end == '\0') g_counted_pcs[g_counted_pc_size++] = static_cast<std::uint32_t>(value);
        if (comma == std::string::npos) break;
        begin = comma + 1u;
    }
    if (g_counted_pc_size != 0u) g_runtime_chain_observers_active = true;
}

inline void count_pc(std::uint32_t pc) noexcept {
    for (std::size_t index = 0u; index < g_counted_pc_size; ++index)
        if (g_counted_pcs[index] == pc) { ++g_counted_pc_hits[index]; return; }
}
}

void report_counted_pcs() {
    for (std::size_t index = 0u; index < g_counted_pc_size; ++index)
        std::cerr << "[count-pc] pc=" << hex32(g_counted_pcs[index])
                  << " hits=" << g_counted_pc_hits[index] << "\n";
}

void set_runtime_heartbeat_hook(RuntimeHeartbeatHook hook, std::uint64_t interval) noexcept {
    g_heartbeat_hook = interval != 0u ? hook : nullptr;
    g_heartbeat_interval = interval;
}

void set_runtime_starvation_hook(RuntimeStarvationHook hook, std::uint64_t interval) noexcept {
    g_starvation_hook = interval != 0u ? hook : nullptr;
    g_starvation_interval = interval;
    g_runtime_starvation_interval_fast = g_starvation_hook != nullptr ? interval : 0u;
}

void set_runtime_pre_dispatch_hook(RuntimePreDispatchHook hook) noexcept {
    g_pre_dispatch_hook = hook;
}
void set_runtime_post_dispatch_hook(RuntimePostDispatchHook hook) noexcept {
    g_post_dispatch_hook = hook;
}
void set_runtime_pre_chained_call_hook(RuntimePreChainedCallHook hook) noexcept {
    g_pre_chained_call_hook = hook;
    if (hook != nullptr) g_runtime_chain_observers_active = true;
}
void set_runtime_post_chained_call_hook(RuntimePostChainedCallHook hook) noexcept {
    g_post_chained_call_hook = hook;
    if (hook != nullptr) g_runtime_chain_observers_active = true;
}

void set_runtime_post_import_hook(RuntimePostImportHook hook) noexcept { g_post_import_hook = hook; }
void set_runtime_thread_identity(std::int32_t uid, const std::string &name) noexcept {
    if (uid != g_runtime_thread_uid) ++g_runtime_thread_switch_generation_fast;
    g_runtime_thread_uid = uid;
    g_runtime_thread_name.fill('\0');
    const std::size_t count = std::min(name.size(), g_runtime_thread_name.size() - 1u);
    std::memcpy(g_runtime_thread_name.data(), name.data(), count);
}
std::int32_t runtime_thread_uid() noexcept { return g_runtime_thread_uid; }
const char *runtime_thread_name() noexcept { return g_runtime_thread_name.data(); }
std::uint32_t runtime_dispatch_pc() noexcept { return g_runtime_dispatch_pc; }
RuntimeExecutionContextToken capture_runtime_execution_context() noexcept {
    return RuntimeExecutionContextToken{g_runtime_thread_uid, g_runtime_thread_switch_generation_fast};
}
bool runtime_execution_context_matches(RuntimeExecutionContextToken token) noexcept {
    return token.thread_uid == g_runtime_thread_uid &&
           token.switch_generation == g_runtime_thread_switch_generation_fast;
}
std::uint64_t runtime_thread_switch_generation() noexcept {
    return g_runtime_thread_switch_generation_fast;
}
bool runtime_thread_switch_generation_matches(std::uint64_t generation) noexcept {
    return generation == g_runtime_thread_switch_generation_fast;
}

Runtime::Runtime(std::uint32_t ram_size) : memory_(ram_size) {
    // Most commercial PSP titles use a few hundred import stubs. Seed a small
    // binding table so first use of a late-numbered import does not reallocate
    // in the middle of guest execution; larger profiles can still grow it.
    import_bindings_.resize(256u);
    hle_histogram_enabled_ = std::getenv("PSPRECOMP_HLE_HISTOGRAM") != nullptr;
#if defined(PSPRECOMP_AOT_PRODUCTION_FASTPATHS)
    track_dispatch_counters_ = false;
#else
    track_dispatch_counters_ =
        std::getenv("PSPRECOMP_REPORT_DISPATCH_COUNT") != nullptr ||
        std::getenv("PSPRECOMP_PROFILE_DISPATCH") != nullptr ||
        std::getenv("PSPRECOMP_COUNT_PC") != nullptr;
#endif
    // PSPRECOMP_NO_CHAIN disables cross-unit chaining outright;
    // PSPRECOMP_CHAIN_DEPTH tunes how deep it may nest without a rebuild.
    chain_depth_limit_ = 48u;
    if (const char *depth = std::getenv("PSPRECOMP_CHAIN_DEPTH")) {
        char *end = nullptr;
        const unsigned long value = std::strtoul(depth, &end, 0);
        if (end != depth && *end == '\0' && value <= 4096u)
            chain_depth_limit_ = static_cast<std::uint32_t>(value);
    }
    if (std::getenv("PSPRECOMP_NO_CHAIN") != nullptr) chain_depth_limit_ = 0u;
}

namespace {
// The six registers the dispatch error messages print are rarely enough to tell
// which operand produced a bad guest address.  Note that the hot-register cache
// (r2/r4-r7/r29/r31) is only materialized back into AllegrexContext by the
// generated outer wrapper on a normal return -- an exception unwinds past that
// flush, so exactly those six read stale here.  Every other register, including
// the callee-saved ones, is current.
void append_gpr_dump(std::ostringstream &message, const AllegrexContext &ctx) {
    static const char *const kGprNames[32] = {
        "zero", "at", "v0", "v1", "a0", "a1", "a2", "a3",
        "t0", "t1", "t2", "t3", "t4", "t5", "t6", "t7",
        "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7",
        "t8", "t9", "k0", "k1", "gp", "sp", "fp", "ra"};
    message << "\n  gpr:";
    for (std::size_t index = 0u; index < 32u; ++index) {
        if (index % 8u == 0u) message << "\n   ";
        message << ' ' << kGprNames[index] << '=' << hex32(ctx.gpr[index]);
    }
    message << "\n  (r2/r4-r7/r29/r31 may be stale: hot-register cache not flushed on unwind)";
}
}

bool Runtime::run_starvation_boundary(AllegrexContext &ctx) {
    const std::uint64_t interval = g_runtime_starvation_interval_fast;
    if (g_starvation_hook == nullptr || interval == 0u) return true;
    // Preserve excess work if a context switch deferred several boundaries.
    dispatches_since_import_ -= std::min(dispatches_since_import_, interval);
    const RuntimeExecutionContextToken before = capture_runtime_execution_context();
    g_starvation_hook(*this, ctx);
    const bool same_context = runtime_execution_context_matches(before);
    if (!same_context) chain_context_invalidated_ = true;
    return same_context;
}

bool Runtime::account_dispatch_work(AllegrexContext &ctx, bool allow_preemption) {
#if !defined(PSPRECOMP_AOT_PRODUCTION_FASTPATHS)
    if (track_dispatch_counters_) ++dispatch_work_count_;
#endif
    const std::uint64_t interval = g_runtime_starvation_interval_fast;
    if (interval == 0u) return true;
    ++dispatches_since_import_;
    if (!allow_preemption || dispatches_since_import_ < interval) return true;
    return run_starvation_boundary(ctx);
}

bool Runtime::invoke_chained_call(AllegrexContext &ctx, GuestMemory::AotFastView *shared_aot_mem) {
    if (scheduled_) return false;
#if !defined(PSPRECOMP_AOT_PRODUCTION_FASTPATHS)
    count_pc(ctx.pc);
#endif
    if (chain_depth_ >= chain_depth_limit_) return false;

    // Indirect jalr/vcall targets usually land in ordinary generated code too.
    // Prefer the tiny dense unit table. Units overlapped by a host/import
    // replacement are poisoned and fall back to exact PC lookup. Ownership is
    // still guarded on every native chain frame because a nested descendant
    // can cross the scheduler boundary even when this immediate unit is clean.
    // dynamic JR/JALR chains used to canonicalize the same target
    // twice: once in lookup_generated_unit() and again to locate the compact
    // direct-entry function. Do the dense generated-unit probe once and reuse
    // its unit index for both function and entry lookup.
    RecompiledFunction function = nullptr;
    RecompiledEntryFunction entry_function = nullptr;
    bool clean_generated_unit = false;
    if (generated_unit_layout_valid_ && generated_unit_span_ != 0u) {
        const std::uint32_t canonical_pc = memory_.canonical(ctx.pc);
        if (canonical_pc >= generated_unit_base_) {
            const std::uint32_t unit_delta = canonical_pc - generated_unit_base_;
            const std::uint32_t unit_index = generated_unit_span_ == 16384u
                ? (unit_delta >> 14u) : (unit_delta / generated_unit_span_);
            if (unit_index < kGeneratedUnitFastCapacity) {
                function = generated_units_[unit_index];
                if (function != nullptr && generated_unit_disabled_[unit_index] == 0u) {
                    // A clean generated unit cannot switch PSP ownership by calling a
                    // host/HLE replacement inline: generated import/override edges
                    // always unwind to outer dispatch. Scheduler switches reachable
                    // through nested native chains set chain_context_invalidated_.
                    // Remember that fact so the common dynamic JR/JALR path can use
                    // the same Runtime-local guard as compile-time direct chains and
                    // avoid two process-global generation loads per native call.
                    clean_generated_unit = true;
                    if (shared_aot_mem != nullptr)
                        entry_function = generated_unit_entries_[unit_index];
                }
            }
        }
    }
    if (function == nullptr) {
        const std::uint32_t delta = memory_.canonical(ctx.pc) - direct_base_;
        if ((delta & 3u) != 0u) return false;
        const std::size_t index = static_cast<std::size_t>(delta) / 4u;
        if (index >= direct_chainable_.size()) return false;
        function = direct_chainable_[index];
        if (function == nullptr) return false;
    }

#if !defined(PSPRECOMP_AOT_PRODUCTION_FASTPATHS)
    const std::uint32_t target_pc = ctx.pc;
    const std::uint32_t native_depth = chain_depth_;
#endif
    // Host/profile targets retain the global generation guard because they may
    // switch PSP ownership directly. Clean generated units use the same local
    // invalidation byte as compile-time direct chains: any nested scheduler
    // boundary (or dynamic host/profile descendant below) marks the complete
    // live native chain stale. This removes the global generation load pair from
    // the common generated JR/JALR path without weakening ownership safety.
    const std::uint64_t caller_generation = clean_generated_unit
        ? 0u : g_runtime_thread_switch_generation_fast;

    // Match outer-dispatch ordering: the caller segment ends at this transfer
    // and must be charged before the callee starts. If that boundary switches
    // PSP ownership, do not enter the callee from the stale native caller.
    if (!account_dispatch_work(ctx, true)) return false;
#if !defined(PSPRECOMP_AOT_PRODUCTION_FASTPATHS)
    if (g_pre_chained_call_hook != nullptr)
        g_pre_chained_call_hook(*this, ctx, target_pc, native_depth);
#endif
    struct DepthGuard {
        std::uint32_t &depth;
        explicit DepthGuard(std::uint32_t &value) : depth(value) { ++depth; }
        ~DepthGuard() { --depth; }
    } guard(chain_depth_);
    if (entry_function != nullptr && shared_aot_mem != nullptr) {
        entry_function(*this, ctx, 0u, *shared_aot_mem);
    } else {
        function(*this, ctx);
    }
#if !defined(PSPRECOMP_AOT_PRODUCTION_FASTPATHS)
    if (g_post_chained_call_hook != nullptr)
        g_post_chained_call_hook(*this, ctx, target_pc, native_depth);
    if (track_dispatch_counters_) ++chained_dispatches_;
#endif

    if (clean_generated_unit) {
        // A descendant scheduler/host boundary already invalidated this native
        // ancestry. Account this dynamic dispatch as work, but do not execute a
        // second preemption boundary from stale guest registers.
        if (chain_context_invalidated_) {
            return false;
        }
        return account_dispatch_work(ctx, true);
    }

    // Dynamic targets that fell back to an exact host/profile function may
    // switch PSP ownership without passing through run_starvation_boundary().
    // Keep the generation guard for those targets and propagate invalidation so
    // any clean generated ancestors can use their cheaper local guard safely.
    if (caller_generation != g_runtime_thread_switch_generation_fast) {
        chain_context_invalidated_ = true;
        return false;
    }
    return account_dispatch_work(ctx, true);
}

bool Runtime::invoke_chained_unit(AllegrexContext &ctx, std::uint32_t unit_index,
                                  GuestMemory::AotFastView *shared_aot_mem) {
    if (scheduled_) return false;
#if !defined(PSPRECOMP_AOT_PRODUCTION_FASTPATHS)
    count_pc(ctx.pc);
#endif
    if (chain_depth_ >= chain_depth_limit_) return false;
    if (unit_index >= kGeneratedUnitFastCapacity || !generated_unit_layout_valid_) return false;
    RecompiledFunction function = generated_units_[unit_index];
    if (function == nullptr) return false;

#if !defined(PSPRECOMP_AOT_PRODUCTION_FASTPATHS)
    const std::uint32_t target_pc = ctx.pc;
    const std::uint32_t native_depth = chain_depth_;
#endif
    const std::uint64_t caller_generation = g_runtime_thread_switch_generation_fast;
    if (!account_dispatch_work(ctx, true)) return false;
#if !defined(PSPRECOMP_AOT_PRODUCTION_FASTPATHS)
    if (g_pre_chained_call_hook != nullptr)
        g_pre_chained_call_hook(*this, ctx, target_pc, native_depth);
#endif
    struct DepthGuard {
        std::uint32_t &depth;
        explicit DepthGuard(std::uint32_t &value) : depth(value) { ++depth; }
        ~DepthGuard() { --depth; }
    } guard(chain_depth_);
    if (shared_aot_mem != nullptr && generated_unit_entries_[unit_index] != nullptr) {
        generated_unit_entries_[unit_index](*this, ctx, 0u, *shared_aot_mem);
    } else {
        function(*this, ctx);
    }
#if !defined(PSPRECOMP_AOT_PRODUCTION_FASTPATHS)
    if (g_post_chained_call_hook != nullptr)
        g_post_chained_call_hook(*this, ctx, target_pc, native_depth);
    if (track_dispatch_counters_) ++chained_dispatches_;
#endif

    // A descendant scheduler boundary may have switched the PSP context while
    // this frame was active. Never let a stale native caller resume it.
    if (caller_generation != g_runtime_thread_switch_generation_fast) {
        chain_context_invalidated_ = true;
        return false;
    }
    return account_dispatch_work(ctx, true);
}

void Runtime::register_generated_unit(std::uint32_t unit_index,
                                      std::uint32_t unit_address,
                                      std::uint32_t unit_span,
                                      RecompiledFunction function,
                                      RecompiledEntryFunction entry_function) {
    if (function == nullptr || unit_span == 0u || !generated_unit_layout_valid_) return;
    if (unit_index >= kGeneratedUnitFastCapacity) return;
    const std::uint32_t canonical_address = memory_.canonical(unit_address);
    const std::uint64_t offset = static_cast<std::uint64_t>(unit_index) * unit_span;
    if (canonical_address < offset) return;
    const std::uint32_t base = canonical_address - static_cast<std::uint32_t>(offset);
    if (generated_unit_span_ == 0u) {
        generated_unit_base_ = base;
        generated_unit_span_ = unit_span;
    } else if (generated_unit_base_ != base || generated_unit_span_ != unit_span) {
        // Mixed automatic-codegen layouts are unsupported. Permanently disable
        // the optional dense path for this Runtime; exact PC dispatch remains.
        generated_units_.fill(nullptr);
        generated_unit_disabled_.fill(0u);
        generated_unit_base_ = 0u;
        generated_unit_span_ = 0u;
        generated_unit_layout_valid_ = false;
        return;
    }
    if (generated_unit_disabled_[unit_index] == 0u)
        generated_units_[unit_index] = function;
    generated_unit_entries_[unit_index] = entry_function;
}

bool Runtime::invoke_isolated_aot(std::uint32_t address, AllegrexContext &ctx) {
    if (scheduled_) return false; // scheduler owns every guest execution boundary
    const RecompiledFunction function = lookup_function(address);
    if (function == nullptr) return false;
    ctx.pc = address;
    function(*this, ctx);
    ctx.gpr[0] = 0u;
    return true;
}

std::vector<std::pair<std::string, std::uint64_t>> Runtime::hle_histogram() const {
    std::vector<std::pair<std::string, std::uint64_t>> entries(hle_histogram_.begin(), hle_histogram_.end());
    std::sort(entries.begin(), entries.end(), [](const auto &left, const auto &right) {
        if (left.second != right.second) return left.second > right.second;
        return left.first < right.first;
    });
    return entries;
}

void Runtime::report_hle_histogram(std::size_t limit) const {
    if (!hle_histogram_enabled_) return;
    const auto entries = hle_histogram();
    std::uint64_t total = 0u;
    for (const auto &entry : entries) total += entry.second;
    std::cerr << "[hle-histogram] unique=" << entries.size() << " calls=" << total << "\n";
    for (std::size_t index = 0; index < std::min(limit, entries.size()); ++index) {
        const auto &entry = entries[index];
        std::cerr << "[hle-histogram] " << entry.first << " count=" << entry.second
                  << " name=" << nids_.resolve(entry.first.substr(0, entry.first.find(':')),
                                               static_cast<std::uint32_t>(
                                                   std::strtoul(entry.first.substr(entry.first.find(':') + 1u).c_str(),
                                                                nullptr, 16)))
                                        .value_or("unknown")
                  << "\n";
    }
}
NidRegistry &Runtime::nids() noexcept { return nids_; }
const NidRegistry &Runtime::nids() const noexcept { return nids_; }

void Runtime::register_function(std::uint32_t address, RecompiledFunction function, std::string name) {
    if (!function) throw Error("Attempted to register a null recompiled function");
    functions_[address] = FunctionEntry{function, std::move(name)};
    const std::uint32_t c = memory_.canonical(address);
    if ((c & 3u) != 0u || c < GuestMemory::kPhysicalBase) return;

    // The direct table covers only the window that actually holds registered
    // code.  Spanning the whole 32 MiB of guest RAM made it a 64 MiB array that
    // every outer dispatch probed at an effectively random offset, so the hot
    // path took a cache/TLB miss per dispatch.  Growing on demand keeps it at
    // the size of the executable image instead.
    constexpr std::size_t chunk = 1024u * 1024u / 4u;
    const auto shift_forward = [](std::vector<RecompiledFunction> &table, std::size_t slots) {
        std::vector<RecompiledFunction> grown(table.size() + slots, nullptr);
        std::copy(table.begin(), table.end(), grown.begin() + static_cast<std::ptrdiff_t>(slots));
        table = std::move(grown);
    };
    if (direct_functions_.empty()) {
        direct_base_ = c & ~0xFFFFFu;  // 1 MiB-aligned window start
        direct_functions_.assign(chunk, nullptr);
        direct_chainable_.assign(chunk, nullptr);
    } else if (c < direct_base_) {
        const std::size_t slots = static_cast<std::size_t>(direct_base_ - (c & ~0xFFFFFu)) / 4u;
        shift_forward(direct_functions_, slots);
        shift_forward(direct_chainable_, slots);
        direct_base_ = c & ~0xFFFFFu;
    }
    const std::size_t index = static_cast<std::size_t>(c - direct_base_) / 4u;
    if (index >= direct_functions_.size()) {
        const std::size_t grown = ((index / chunk) + 1u) * chunk;
        direct_functions_.resize(grown, nullptr);
        direct_chainable_.resize(grown, nullptr);
    }
    direct_functions_[index] = function;
    // Import wrappers and HLE entries are deliberately excluded: chaining must
    // never run one inline, because they are where thread switches happen.
    // Assign unconditionally -- an import stub can also be covered by a unit,
    // and a later import registration has to clear the earlier unit pointer or
    // chaining would keep running the raw code instead of the wrapper.
    const auto &registered = functions_[address].name;
    const bool chainable = registered.starts_with("recomp_unit_");
    direct_chainable_[index] = chainable ? function : nullptr;

    if (!chainable && generated_unit_span_ != 0u && c >= generated_unit_base_) {
        const std::uint32_t unit_delta = c - generated_unit_base_;
        const std::size_t unit_index = static_cast<std::size_t>(unit_delta / generated_unit_span_);
        if (unit_index < kGeneratedUnitFastCapacity) {
            generated_unit_disabled_[unit_index] = 1u;
            generated_units_[unit_index] = nullptr;
        }
    }
}

Runtime::RecompiledFunction Runtime::lookup_function(std::uint32_t address) const noexcept {
    const std::uint32_t c = memory_.canonical(address);
    const std::uint32_t delta = c - direct_base_;
    if ((delta & 3u) == 0u) {
        const std::size_t index = static_cast<std::size_t>(delta) / 4u;
        if (index < direct_functions_.size() && direct_functions_[index] != nullptr)
            return direct_functions_[index];
    }
    // A canonical direct-table slot can intentionally be cleared/poisoned by
    // an overlay while an exact raw-address registration remains valid.  The
    // unordered map is authoritative, so a null fast slot must fall back here
    // instead of being mistaken for an unregistered guest PC.
    const auto found = functions_.find(address);
    return found != functions_.end() ? found->second.function : nullptr;
}

Runtime::RecompiledFunction Runtime::lookup_generated_unit(std::uint32_t address) const noexcept {
    if (!generated_unit_layout_valid_ || generated_unit_span_ == 0u) return nullptr;
    const std::uint32_t c = memory_.canonical(address);
    if (c < generated_unit_base_) return nullptr;
    const std::uint32_t delta = c - generated_unit_base_;
    const std::size_t unit_index = generated_unit_span_ == 16384u
        ? static_cast<std::size_t>(delta >> 14u)
        : static_cast<std::size_t>(delta / generated_unit_span_);
    if (unit_index >= kGeneratedUnitFastCapacity) return nullptr;
    return generated_units_[unit_index];
}

const Runtime::FunctionEntry *Runtime::lookup_entry(std::uint32_t address) const noexcept {
    const auto found = functions_.find(address);
    return found != functions_.end() ? &found->second : nullptr;
}

std::string Runtime::hle_key(std::string_view library, std::uint32_t nid) {
    std::string key;
    key.reserve(library.size() + 11u);
    key.append(library);
    key.push_back(':');
    key.append(hex32(nid));
    return key;
}

void Runtime::register_hle(std::string library, std::uint32_t nid, HleFunction function) {
    hle_[std::move(library)][nid] = std::move(function);
}

void Runtime::observe_registered_hle(HleObservation observer) {
    if (!observer) throw std::invalid_argument("Missing HLE observer");
    for (auto &library_entry : hle_) {
        for (auto &function_entry : library_entry.second) {
            auto &function = function_entry.second;
            // Explicit value captures also work on Clang versions without
            // structured-binding capture support (e.g. Ubuntu 22.04).
            function = [original=std::move(function), library=library_entry.first,
                        nid=function_entry.first, observer](Runtime &r, AllegrexContext &c) {
                const auto pc=c.pc, a0=c.gpr[4], a1=c.gpr[5];
                original(r,c);
                observer(library,nid,pc,a0,a1,c.gpr[2],r.stopped());
            };
        }
    }
}

bool Runtime::has_hle(std::string_view library, std::uint32_t nid) const {
    const auto it = hle_.find(library);
    return it != hle_.end() && it->second.contains(nid);
}

bool Runtime::has_function(std::uint32_t address) const { return (!scheduled_||scheduled_code_available(address))&&lookup_function(address) != nullptr; }
Runtime::RecompiledFunction Runtime::registered_function_at(std::uint32_t address) const noexcept {
    return lookup_function(address);
}
std::size_t Runtime::function_count() const noexcept { return functions_.size(); }

void Runtime::set_game_root(std::filesystem::path root) { game_root_ = std::filesystem::weakly_canonical(std::move(root)); }
const std::filesystem::path &Runtime::game_root() const noexcept { return game_root_; }

std::filesystem::path Runtime::translate_path(const std::string &psp_path) const {
    std::string relative = psp_path;
    const auto colon = relative.find(':');
    if (colon != std::string::npos) relative.erase(0, colon + 1u);
    while (!relative.empty() && (relative.front() == '/' || relative.front() == '\\')) relative.erase(relative.begin());
    std::replace(relative.begin(), relative.end(), '\\', '/');
    std::filesystem::path clean;
    for (const auto &part : std::filesystem::path(relative)) {
        if (part == "..") throw Error("Rejected PSP path traversal: " + psp_path);
        if (part != ".") clean /= part;
    }
    return game_root_ / clean;
}

void Runtime::set_scheduled_import_links(std::unordered_map<std::uint32_t,std::uint32_t> links) {
    if (!scheduled_) throw Error("Native import linking requires scheduled execution");
    for (const auto &[stub,target]:links) {
        if (stub==target || !has_function(stub) || !has_function(target) || links.contains(target))
            throw Error("Invalid native import route at " + hex32(stub));
    }
    scheduled_import_links_=std::move(links);
}

bool Runtime::scheduled_code_available(std::uint32_t pc) const noexcept {
    const auto canonical=memory_.canonical(pc);
    return std::none_of(unavailable_code_.begin(),unavailable_code_.end(),[&](auto range){return canonical>=range.first&&canonical<range.second;});
}
void Runtime::set_scheduled_code_available(std::uint32_t begin,std::uint32_t end,bool available) {
    if(!scheduled_||begin>=end||begin<0x08800000u||end>std::uint64_t(GuestMemory::kPhysicalBase)+memory_.size())throw Error("Invalid scheduled module code range");
    auto range=std::make_pair(begin,end);
    auto i=std::find(unavailable_code_.begin(),unavailable_code_.end(),range);
    if(available){if(i!=unavailable_code_.end())unavailable_code_.erase(i);}
    else if(i==unavailable_code_.end())unavailable_code_.push_back(range);
}
bool Runtime::step_scheduled(std::uint32_t block_budget) {
    if (!scheduled_ || stopped_ || block_budget == 0) return false;
    if(!scheduled_code_available(cpu_.pc)){stop("Execution of inactive native module at "+hex32(cpu_.pc));return false;}
    if (!scheduled_import_links_.empty()) {
        if (auto link=scheduled_import_links_.find(cpu_.pc);link!=scheduled_import_links_.end()) {
            // Equivalent to a linked import stub's direct jump and nop delay slot.
            // The original caller's RA, GP, arguments, stack and all other state survive.
            if (auto *profile=ScheduledDispatchProfile::for_runtime(*this)) profile->link();
            cpu_.pc=link->second;
            cpu_.gpr[0]=0;
            return true;
        }
    }
    const auto function = lookup_function(cpu_.pc);
    if (!function) { stop("No recompiled function registered at " + hex32(cpu_.pc)); return false; }
    blocks_left_ = block_budget;
    chain_context_invalidated_ = false;
    if (auto *profile=ScheduledDispatchProfile::for_runtime(*this); profile && profile->select()) {
        auto *entry=lookup_entry(cpu_.pc);
        if (!entry) entry=lookup_entry(GuestMemory::canonical(cpu_.pc));
        auto &bucket=profile->bucket(function,GuestMemory::canonical(cpu_.pc),
            entry && entry->function==function ? std::string_view(entry->name) : std::string_view("unnamed"));
        profile->timed(bucket,block_budget,blocks_left_,[&]{function(*this,cpu_);});
    } else function(*this, cpu_);
    cpu_.gpr[0] = 0;
    return !stopped_;
}

void Runtime::run(std::uint32_t entry, std::uint64_t max_dispatches) {
    if (scheduled_) { stop("Use Scheduler::run for scheduled execution"); return; }
    stopped_ = false;
    stop_reason_.clear();
    cpu_.pc = entry;
    load_counted_pcs();
    const bool profile_dispatch = std::getenv("PSPRECOMP_PROFILE_DISPATCH") != nullptr;
    const auto parse_environment_u64 = [](const char *name, std::uint64_t fallback = 0u) {
        const char *text = std::getenv(name);
        if (text == nullptr || *text == '\0') return fallback;
        char *end = nullptr;
        const unsigned long long value = std::strtoull(text, &end, 0);
        return end != text && *end == '\0' ? static_cast<std::uint64_t>(value) : fallback;
    };
    const std::uint64_t profile_dispatch_start =
        parse_environment_u64("PSPRECOMP_PROFILE_DISPATCH_START");
    const std::uint64_t profile_dispatch_count =
        parse_environment_u64("PSPRECOMP_PROFILE_DISPATCH_COUNT");
    std::unordered_map<std::uint32_t, std::uint64_t> dispatch_counts;
    if (profile_dispatch) dispatch_counts.reserve(4096u);
    struct DispatchSnapshot {
        std::uint32_t pc{};
        std::uint32_t a0{};
        std::uint32_t a1{};
        std::uint32_t a2{};
        std::uint32_t a3{};
        std::uint32_t sp{};
        std::uint32_t ra{};
        std::int32_t thread_uid{-1};
        std::array<char, 64> thread_name{};
    };
    std::array<DispatchSnapshot, 64> recent_dispatches{};
    std::size_t recent_count = 0u;
    std::size_t recent_next = 0u;
    const bool trace_on_error = std::getenv("PSPRECOMP_TRACE_ON_ERROR") != nullptr;
    std::uint32_t trace_pc = 0u;
    bool trace_pc_enabled = false;
    if (const char *trace_pc_text = std::getenv("PSPRECOMP_TRACE_PC")) {
        char *end = nullptr;
        trace_pc = static_cast<std::uint32_t>(std::strtoul(trace_pc_text, &end, 0));
        trace_pc_enabled = end != trace_pc_text && *end == '\0';
    }
    const bool trace_dispatch = std::getenv("PSPRECOMP_TRACE") != nullptr;
    const bool strict_pc_progress = std::getenv("PSPRECOMP_STRICT_PC_PROGRESS") != nullptr;
    const bool diagnostic_dispatch = profile_dispatch || trace_on_error || trace_pc_enabled || trace_dispatch;
    const bool deferred_profile_only = profile_dispatch && profile_dispatch_start != 0u &&
        !trace_on_error && !trace_pc_enabled && !trace_dispatch;
    if (deferred_profile_only) {
        const std::uint64_t profile_end = profile_dispatch_count == 0u ||
            profile_dispatch_start > std::numeric_limits<std::uint64_t>::max() - profile_dispatch_count
            ? max_dispatches
            : std::min(max_dispatches, profile_dispatch_start + profile_dispatch_count);
        std::uint64_t dispatch = 0u;
        auto execute_once = [&]() {
            const std::uint32_t before = cpu_.pc;
            chain_context_invalidated_ = false;
            const std::int32_t dispatch_thread_uid = g_runtime_thread_uid;
            const std::uint64_t dispatch_generation = g_runtime_thread_switch_generation_fast;
            RecompiledFunction function = lookup_function(before);
            if (function == nullptr) {
                stop("No recompiled function registered at " + hex32(before));
                return;
            }
            g_runtime_dispatch_pc = before;
            count_pc(before);
            if (g_pre_dispatch_hook != nullptr)
                g_pre_dispatch_hook(*this, cpu_, before, dispatch_thread_uid);
            try {
                function(*this, cpu_);
            } catch (const Error &e) {
                const FunctionEntry *function_entry = lookup_entry(before);
                const std::string name = function_entry != nullptr ? function_entry->name : "unknown";
                std::ostringstream message;
                message << e.what() << " while executing " << name
                        << " dispatch=" << hex32(before) << " guest_pc=" << hex32(cpu_.pc)
                        << " (a0=" << hex32(cpu_.gpr[4]) << ", a1=" << hex32(cpu_.gpr[5])
                        << ", a2=" << hex32(cpu_.gpr[6]) << ", a3=" << hex32(cpu_.gpr[7])
                        << ", sp=" << hex32(cpu_.gpr[29]) << ", ra=" << hex32(cpu_.gpr[31]) << ")";
                append_gpr_dump(message, cpu_);
                throw Error(message.str());
            }
            cpu_.gpr[0] = 0u;
            if (!stopped_ && g_post_dispatch_hook != nullptr)
                g_post_dispatch_hook(*this, cpu_, before, dispatch_thread_uid);
            if (!stopped_) {
                const bool same_context = dispatch_generation == g_runtime_thread_switch_generation_fast;
                if (same_context || !chain_context_invalidated_)
                    (void)account_dispatch_work(cpu_, same_context);
            }
            if (!stopped_ && strict_pc_progress && cpu_.pc == before) {
                const FunctionEntry *function_entry = lookup_entry(before);
                const std::string name = function_entry != nullptr ? function_entry->name : "unknown";
                stop("Recompiled function returned without changing PC: " + name + " at " + hex32(before));
            }
        };
        for (; dispatch < std::min(profile_dispatch_start, max_dispatches) && !stopped_; ++dispatch)
            execute_once();
        for (; dispatch < profile_end && !stopped_; ++dispatch) {
            ++dispatch_counts[cpu_.pc];
            execute_once();
        }
        std::vector<std::pair<std::uint32_t, std::uint64_t>> hot(dispatch_counts.begin(), dispatch_counts.end());
        std::sort(hot.begin(), hot.end(), [](const auto &left, const auto &right) {
            return left.second > right.second;
        });
        std::cerr << "[profile-window] start=" << profile_dispatch_start
                  << " executed=" << dispatch
                  << " sampled=" << (dispatch >= profile_dispatch_start ? dispatch - profile_dispatch_start : 0u)
                  << " pc=" << hex32(cpu_.pc) << " unique=" << hot.size() << "\n";
        const std::size_t count = std::min<std::size_t>(30u, hot.size());
        for (std::size_t index = 0; index < count; ++index) {
            const FunctionEntry *profile_entry = lookup_entry(hot[index].first);
            std::cerr << "[profile-window] " << hex32(hot[index].first)
                      << " count=" << hot[index].second
                      << " name=" << (profile_entry != nullptr ? profile_entry->name : "unknown") << "\n";
        }
        if (!stopped_) stop("Dispatch profile window complete at " + hex32(cpu_.pc));
        return;
    }
    if (!diagnostic_dispatch) {
        const std::uint64_t progress_every = parse_environment_u64("PSPRECOMP_PROGRESS_EVERY");
        std::uint64_t next_progress = progress_every;
        const RuntimeHeartbeatHook heartbeat = g_heartbeat_hook;
        const std::uint64_t heartbeat_every = heartbeat != nullptr ? g_heartbeat_interval : 0u;
        std::uint64_t next_heartbeat = heartbeat_every;
        const RuntimeStarvationHook starvation = g_starvation_hook;
        const std::uint64_t starvation_every = starvation != nullptr ? g_starvation_interval : 0u;
        std::uint64_t executed_dispatches = 0u;
        for (; executed_dispatches < max_dispatches && !stopped_; ++executed_dispatches) {
            const std::uint32_t before = cpu_.pc;
            chain_context_invalidated_ = false;
            const std::int32_t dispatch_thread_uid = g_runtime_thread_uid;
            const std::uint64_t dispatch_generation = g_runtime_thread_switch_generation_fast;
            // Most outer dispatches are ordinary AOT PCs.  Resolve those
            // through the tiny generated-unit table first; the old per-PC
            // table spans several MiB and an effectively random probe here can
            // cost a cache/TLB miss at every outer return.  Any unit containing
            // a host/import override is poisoned at registration and falls
            // back to exact per-PC dispatch automatically.
            RecompiledFunction function = lookup_generated_unit(before);
            if (function == nullptr) function = lookup_function(before);
            if (function == nullptr) {
                stop("No recompiled function registered at " + hex32(before));
                break;
            }
            g_runtime_dispatch_pc = before;
            count_pc(before);
            if (g_pre_dispatch_hook != nullptr)
                g_pre_dispatch_hook(*this, cpu_, before, dispatch_thread_uid);
            try {
                function(*this, cpu_);
            } catch (const Error &e) {
                const FunctionEntry *function_entry = lookup_entry(before);
                const std::string name = function_entry != nullptr ? function_entry->name : "unknown";
                std::ostringstream message;
                message << e.what() << " while executing " << name
                        << " dispatch=" << hex32(before) << " guest_pc=" << hex32(cpu_.pc)
                        << " (a0=" << hex32(cpu_.gpr[4]) << ", a1=" << hex32(cpu_.gpr[5])
                        << ", a2=" << hex32(cpu_.gpr[6]) << ", a3=" << hex32(cpu_.gpr[7])
                        << ", sp=" << hex32(cpu_.gpr[29]) << ", ra=" << hex32(cpu_.gpr[31]) << ")";
                append_gpr_dump(message, cpu_);
                throw Error(message.str());
            }
            // `$zero` is now enforced at every generated/HLE write site. Do not
            // dirty the context register cache line after every outer dispatch.
            if (!stopped_ && g_post_dispatch_hook != nullptr)
                g_post_dispatch_hook(*this, cpu_, before, dispatch_thread_uid);
            if (progress_every != 0u && executed_dispatches + 1u >= next_progress) {
                std::cerr << "[progress] dispatch=" << (executed_dispatches + 1u)
                          << " pc=" << hex32(cpu_.pc) << "\n";
                next_progress += progress_every;
            }
            if (heartbeat_every != 0u && executed_dispatches + 1u >= next_heartbeat) {
                heartbeat(executed_dispatches + 1u, cpu_.pc);
                next_heartbeat += heartbeat_every;
            }
            if (starvation_every != 0u && starvation != nullptr) {
                const bool same_context = dispatch_generation == g_runtime_thread_switch_generation_fast;
                if (same_context || !chain_context_invalidated_)
                    (void)account_dispatch_work(cpu_, same_context);
            }
            if (!stopped_ && strict_pc_progress && cpu_.pc == before) {
                const FunctionEntry *function_entry = lookup_entry(before);
                const std::string name = function_entry != nullptr ? function_entry->name : "unknown";
                stop("Recompiled function returned without changing PC: " + name + " at " + hex32(before));
            }
        }
        if (std::getenv("PSPRECOMP_REPORT_DISPATCH_COUNT") != nullptr) {
            std::cerr << "[dispatch-count] executed=" << executed_dispatches
                      << " chained=" << chained_dispatches_
                      << " total=" << (executed_dispatches + chained_dispatches_)
                      << " pc=" << hex32(cpu_.pc) << "\n";
        }
        if (!stopped_ && max_dispatches != 0u)
            stop("Dispatch limit reached at " + hex32(cpu_.pc));
        return;
    }
    for (std::uint64_t dispatch = 0; dispatch < max_dispatches && !stopped_; ++dispatch) {
        if (profile_dispatch) ++dispatch_counts[cpu_.pc];
        const std::uint32_t before = cpu_.pc;
        chain_context_invalidated_ = false;
        const std::uint64_t dispatch_generation = g_runtime_thread_switch_generation_fast;
        RecompiledFunction function = lookup_function(before);
        const FunctionEntry *function_entry = lookup_entry(before);
        if (function == nullptr) {
            if (trace_on_error) {
                std::cerr << "[recent-dispatches] missing-function oldest-to-newest count=" << recent_count << "\n";
                const std::size_t first = (recent_next + recent_dispatches.size() - recent_count) % recent_dispatches.size();
                for (std::size_t index = 0; index < recent_count; ++index) {
                    const DispatchSnapshot &snapshot = recent_dispatches[(first + index) % recent_dispatches.size()];
                    std::cerr << "[recent] uid=" << snapshot.thread_uid
                              << " name=" << snapshot.thread_name.data()
                              << " pc=" << hex32(snapshot.pc)
                              << " a0=" << hex32(snapshot.a0)
                              << " a1=" << hex32(snapshot.a1)
                              << " a2=" << hex32(snapshot.a2)
                              << " a3=" << hex32(snapshot.a3)
                              << " sp=" << hex32(snapshot.sp)
                              << " ra=" << hex32(snapshot.ra) << "\n";
                }
            }
            stop("No recompiled function registered at " + hex32(before));
            break;
        }
        g_runtime_dispatch_pc = before;
        count_pc(before);
        DispatchSnapshot current_snapshot{};
        current_snapshot.pc = before;
        current_snapshot.a0 = cpu_.gpr[4];
        current_snapshot.a1 = cpu_.gpr[5];
        current_snapshot.a2 = cpu_.gpr[6];
        current_snapshot.a3 = cpu_.gpr[7];
        current_snapshot.sp = cpu_.gpr[29];
        current_snapshot.ra = cpu_.gpr[31];
        current_snapshot.thread_uid = g_runtime_thread_uid;
        current_snapshot.thread_name = g_runtime_thread_name;
        recent_dispatches[recent_next] = current_snapshot;
        recent_next = (recent_next + 1u) % recent_dispatches.size();
        recent_count = std::min(recent_count + 1u, recent_dispatches.size());
        if (trace_pc_enabled && before == trace_pc) {
            std::cerr << "[trace-pc] " << hex32(before) << " " << (function_entry != nullptr ? function_entry->name : std::string("unknown"))
                      << " v0=" << hex32(cpu_.gpr[2])
                      << " a0=" << hex32(cpu_.gpr[4])
                      << " a1=" << hex32(cpu_.gpr[5])
                      << " a2=" << hex32(cpu_.gpr[6])
                      << " a3=" << hex32(cpu_.gpr[7])
                      << " s0=" << hex32(cpu_.gpr[16])
                      << " s1=" << hex32(cpu_.gpr[17])
                      << " s2=" << hex32(cpu_.gpr[18])
                      << " s3=" << hex32(cpu_.gpr[19])
                      << " sp=" << hex32(cpu_.gpr[29])
                      << " ra=" << hex32(cpu_.gpr[31]);
            if (memory_.contains(cpu_.gpr[4])) {
                try { std::cerr << " a0str=\"" << memory_.read_c_string(cpu_.gpr[4], 256u) << "\""; } catch (...) {}
            }
            if (memory_.contains(cpu_.gpr[5])) {
                try { std::cerr << " a1str=\"" << memory_.read_c_string(cpu_.gpr[5], 256u) << "\""; } catch (...) {}
            }
            if (std::getenv("PSPRECOMP_TRACE_MEM") != nullptr) {
                for (const auto &[label, address] : std::array<std::pair<const char *, std::uint32_t>, 2>{{{"a0mem", cpu_.gpr[4]}, {"a1mem", cpu_.gpr[5]}}}) {
                    if (!memory_.contains(address, 32u)) continue;
                    std::cerr << " " << label << "=";
                    for (std::uint32_t offset = 0; offset < 32u; offset += 4u)
                        std::cerr << (offset == 0u ? "" : ",") << hex32(memory_.load32(address + offset));
                }
            }
            std::cerr << "\n";
        }
        if (std::getenv("PSPRECOMP_TRACE") != nullptr) {
            std::cerr << "[dispatch] " << hex32(before) << " " << (function_entry != nullptr ? function_entry->name : std::string("unknown"))
                      << " a0=" << hex32(cpu_.gpr[4])
                      << " a1=" << hex32(cpu_.gpr[5])
                      << " a2=" << hex32(cpu_.gpr[6])
                      << " a3=" << hex32(cpu_.gpr[7])
                      << " sp=" << hex32(cpu_.gpr[29])
                      << " ra=" << hex32(cpu_.gpr[31]) << "\n";
        }
        try {
            function(*this, cpu_);
        } catch (const Error &e) {
            if (trace_on_error) {
                std::cerr << "[recent-dispatches] oldest-to-newest count=" << recent_count << "\n";
                const std::size_t first = (recent_next + recent_dispatches.size() - recent_count) % recent_dispatches.size();
                for (std::size_t index = 0; index < recent_count; ++index) {
                    const DispatchSnapshot &snapshot = recent_dispatches[(first + index) % recent_dispatches.size()];
                    std::cerr << "[recent] uid=" << snapshot.thread_uid
                              << " name=" << snapshot.thread_name.data()
                              << " pc=" << hex32(snapshot.pc)
                              << " a0=" << hex32(snapshot.a0)
                              << " a1=" << hex32(snapshot.a1)
                              << " a2=" << hex32(snapshot.a2)
                              << " a3=" << hex32(snapshot.a3)
                              << " sp=" << hex32(snapshot.sp)
                              << " ra=" << hex32(snapshot.ra) << "\n";
                }
            }
            std::ostringstream message;
            message << e.what() << " while executing " << (function_entry != nullptr ? function_entry->name : std::string("unknown")) << " dispatch=" << hex32(before) << " guest_pc=" << hex32(cpu_.pc)
                    << " (a0=" << hex32(cpu_.gpr[4]) << ", a1=" << hex32(cpu_.gpr[5])
                    << ", a2=" << hex32(cpu_.gpr[6]) << ", a3=" << hex32(cpu_.gpr[7])
                    << ", sp=" << hex32(cpu_.gpr[29]) << ", ra=" << hex32(cpu_.gpr[31]) << ")";
            append_gpr_dump(message, cpu_);
            throw Error(message.str());
        }
        cpu_.gpr[0] = 0u;
        if (!stopped_ && g_post_dispatch_hook != nullptr)
            g_post_dispatch_hook(*this, cpu_, before, current_snapshot.thread_uid);
        // Starvation preemption must behave identically under diagnostics, or a
        // traced run would stall where a production run makes progress.
        if (g_starvation_hook != nullptr && g_starvation_interval != 0u) {
            const bool same_context = dispatch_generation == g_runtime_thread_switch_generation_fast;
            if (same_context || !chain_context_invalidated_)
                (void)account_dispatch_work(cpu_, same_context);
        }
        // A recompiled unit may explicitly redispatch to its own entry through
        // a guest jump table or self-loop.  This is legal PSP control flow and
        // must not be confused with a missing PC write.  The dispatch cap still
        // bounds genuine infinite loops.  Keep the old assertion available as
        // an opt-in diagnostic when investigating generated-code fallthrough.
        if (!stopped_ && cpu_.pc == before && strict_pc_progress) {
            if (trace_on_error) {
                std::cerr << "[unchanged-pc] pc=" << hex32(before)
                          << " function=" << (function_entry != nullptr ? function_entry->name : std::string("unknown"))
                          << " v0=" << hex32(cpu_.gpr[2])
                          << " a0=" << hex32(cpu_.gpr[4])
                          << " a1=" << hex32(cpu_.gpr[5])
                          << " a2=" << hex32(cpu_.gpr[6])
                          << " a3=" << hex32(cpu_.gpr[7])
                          << " t0=" << hex32(cpu_.gpr[8])
                          << " t1=" << hex32(cpu_.gpr[9])
                          << " t2=" << hex32(cpu_.gpr[10])
                          << " t3=" << hex32(cpu_.gpr[11])
                          << " sp=" << hex32(cpu_.gpr[29])
                          << " ra=" << hex32(cpu_.gpr[31]) << "\n";
            }
            stop("Recompiled function returned without changing PC: " + (function_entry != nullptr ? function_entry->name : std::string("unknown")) + " at " + hex32(before));
        }
    }
    if (!stopped_ && max_dispatches != 0u) {
        if (trace_on_error) {
            std::cerr << "[recent-dispatches] dispatch-limit oldest-to-newest count=" << recent_count << "\n";
            const std::size_t first = (recent_next + recent_dispatches.size() - recent_count) % recent_dispatches.size();
            for (std::size_t index = 0; index < recent_count; ++index) {
                const DispatchSnapshot &snapshot = recent_dispatches[(first + index) % recent_dispatches.size()];
                std::cerr << "[recent] uid=" << snapshot.thread_uid
                          << " name=" << snapshot.thread_name.data()
                          << " pc=" << hex32(snapshot.pc)
                          << " a0=" << hex32(snapshot.a0)
                          << " a1=" << hex32(snapshot.a1)
                          << " a2=" << hex32(snapshot.a2)
                          << " a3=" << hex32(snapshot.a3)
                          << " sp=" << hex32(snapshot.sp)
                          << " ra=" << hex32(snapshot.ra) << "\n";
            }
        }
        if (profile_dispatch) {
            std::vector<std::pair<std::uint32_t, std::uint64_t>> hot(dispatch_counts.begin(), dispatch_counts.end());
            std::sort(hot.begin(), hot.end(), [](const auto &left, const auto &right) {
                return left.second > right.second;
            });
            std::cerr << "[profile] dispatch limit pc=" << hex32(cpu_.pc)
                      << " unique=" << hot.size() << "\n";
            const std::size_t count = std::min<std::size_t>(20u, hot.size());
            for (std::size_t index = 0; index < count; ++index) {
                const auto function = functions_.find(hot[index].first);
                std::cerr << "[profile] " << hex32(hot[index].first)
                          << " count=" << hot[index].second
                          << " name=" << (function != functions_.end() ? function->second.name : "unknown")
                          << "\n";
            }
        }
        stop("Dispatch limit reached at " + hex32(cpu_.pc));
    }
}

void Runtime::stop(std::string reason) { stopped_ = true; stop_reason_ = std::move(reason); }
bool Runtime::stopped() const noexcept { return stopped_; }
const std::string &Runtime::stop_reason() const noexcept { return stop_reason_; }

void Runtime::unsupported(std::uint32_t pc, std::uint32_t instruction, const std::string &reason) {
    stop("Unsupported Allegrex instruction " + hex32(instruction) + " at " + hex32(pc) + ": " + reason);
}

void Runtime::arithmetic_overflow(std::uint32_t pc, std::uint32_t instruction) {
    stop("Allegrex arithmetic overflow for " + hex32(instruction) + " at " + hex32(pc));
}

void Runtime::register_native_fast_path(std::uint32_t address, NativeFastPath function) {
    const std::uint32_t canonical_address = memory_.canonical(address);
    if (!function) {
        native_fast_paths_.erase(canonical_address);
        return;
    }
    native_fast_paths_[canonical_address] = std::move(function);
}

void Runtime::invoke_native_fast_path(std::uint32_t address, AllegrexContext &ctx) {
    const std::uint32_t canonical_address = memory_.canonical(address);
    const std::uint32_t current_pc = memory_.canonical(ctx.pc);

    // A profile may use this entry at an indirect call site whose target varies.
    // If the current target is not the registered native leaf, preserve the old
    // low-overhead direct-chainable fallback without exposing profile details.
    if (current_pc != canonical_address) {
        if (current_pc < direct_base_) return;
        const std::uint32_t delta = current_pc - direct_base_;
        if ((delta & 3u) != 0u) return;
        const std::size_t index = static_cast<std::size_t>(delta) / 4u;
        if (index >= direct_chainable_.size()) return;
        const RecompiledFunction target_function = direct_chainable_[index];
        if (target_function == nullptr) return;
        target_function(*this, ctx);
        ctx.gpr[0] = 0u;
        return;
    }

    const auto fast = native_fast_paths_.find(canonical_address);
    if (fast != native_fast_paths_.end()) {
        fast->second(*this, ctx);
        ctx.gpr[0] = 0u;
        return;
    }

    // Missing profile registration is safe: execute the generated AOT body.
    const RecompiledFunction original = lookup_function(canonical_address);
    if (original == nullptr)
        throw Error("Missing AOT function for native fast path " + hex32(canonical_address));
    original(*this, ctx);
    ctx.gpr[0] = 0u;
}

namespace {
std::uint64_t slow_hle_threshold_us() noexcept {
    static const std::uint64_t threshold = [] {
        const char *text = std::getenv("PSPRECOMP_SLOW_HLE_US");
        if (text == nullptr || *text == '\0') return std::uint64_t{0};
        char *end = nullptr;
        const unsigned long long value = std::strtoull(text, &end, 0);
        return end != text && *end == '\0' ? static_cast<std::uint64_t>(value) : std::uint64_t{0};
    }();
    return threshold;
}

struct SlowHleScope {
    std::string_view library;
    std::uint32_t nid{};
    std::uint32_t pc{};
    std::uint64_t threshold{};
    std::chrono::steady_clock::time_point start{};
    SlowHleScope(std::string_view lib, std::uint32_t n, std::uint32_t guest_pc)
        : library(lib), nid(n), pc(guest_pc), threshold(slow_hle_threshold_us()),
          start(threshold != 0u ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{}) {}
    ~SlowHleScope() {
        if (threshold == 0u) return;
        const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start).count();
        if (elapsed >= static_cast<std::int64_t>(threshold))
            std::cerr << "[psprecomp-slow-hle] " << library << "::" << hex32(nid)
                      << " pc=" << hex32(pc) << " wall_us=" << elapsed << "\n";
    }
};
}

void Runtime::invoke_import_cached(std::uint32_t slot, std::string_view library,
                                   std::uint32_t nid, AllegrexContext &ctx) {
    if (hle_histogram_enabled_) ++hle_histogram_[hle_key(library, nid)];

    const HleFunction *bound = nullptr;
    if (slot < import_bindings_.size()) {
        const auto &cached = import_bindings_[slot];
        if (cached.function && cached.nid == nid && cached.library == library) bound = cached.function;
    }
    if (bound == nullptr) {
        const auto library_it = hle_.find(library);
        const auto function_it = library_it != hle_.end()
            ? library_it->second.find(nid) : HleLibrary::const_iterator{};
        if (library_it == hle_.end() || function_it == library_it->second.end()) {
            const std::string library_name(library);
            const auto name = nids_.resolve(library_name, nid).value_or(hex32(nid));
            stop("Missing HLE import " + library_name + "::" + name);
            return;
        }
        if (slot >= import_bindings_.size()) import_bindings_.resize(static_cast<std::size_t>(slot) + 1u);
        bound = &function_it->second;
        import_bindings_[slot] = {library_it->first, nid, bound};
    }

    {
        SlowHleScope slow_scope(library, nid, ctx.pc);
        (*bound)(*this, ctx);
    }
    if (!scheduled_ && !stopped_ && g_post_import_hook != nullptr) g_post_import_hook(*this, ctx);
}

bool Runtime::invoke_import_direct_cached(std::uint32_t slot, std::string_view library,
                                         std::uint32_t nid, std::uint32_t import_pc,
                                         std::uint32_t return_address, AllegrexContext &ctx) {
    // This path is intentionally opt-in for now. On a measured commercial 1,400-
    // VBlank gameplay oracle it preserved correctness but was neutral/slightly
    // slower than the established outer-dispatch path on the profiling host.
    // Keep the implementation and safety coverage available for targeted A/B
    // work without imposing a regression on low-end production builds.
    static const bool direct_import_enabled =
        std::getenv("PSPRECOMP_DIRECT_IMPORT") != nullptr;
    if (scheduled_ || !direct_import_enabled || g_runtime_chain_observers_active) {
        ctx.pc = import_pc;
        return false;
    }

    // Match the two scheduler-visible dispatch boundaries eliminated by
    // caller -> import-wrapper -> guest-return inlining.  The caller historically
    // materialized the import PC before returning to Runtime::run(), so expose
    // that same next-PC to a timer/preemption hook before entering the HLE.
    ctx.pc = import_pc;
    if (!account_dispatch_work(ctx, true)) {
        chain_context_invalidated_ = true;
        return false;
    }

    const RuntimeExecutionContextToken caller_context = capture_runtime_execution_context();
    invoke_import_cached(slot, library, nid, ctx);
    if (stopped_) return false;

    // Kernel waits and other scheduling HLEs can switch PSP ownership while
    // this native caller remains on the host stack. The old outer import-wrapper
    // dispatch still counted as completed work after such a switch, but it did
    // not run another preemption hook from the newly restored thread. Preserve
    // both details, then invalidate every live native ancestor.
    if (!runtime_execution_context_matches(caller_context)) {
        (void)account_dispatch_work(ctx, false);
        chain_context_invalidated_ = true;
        return false;
    }

    // Generated import wrappers historically normalized an unchanged import PC
    // to $ra. Preserve that exact contract for the direct path. An HLE that
    // intentionally changes PC keeps control of the continuation.
    if (ctx.pc == import_pc) ctx.pc = return_address;

    // Charge the import-wrapper dispatch that the direct path removed. This
    // keeps execution-driven time/preemption cadence aligned with the old path,
    // even for same-thread HLEs that deliberately redirect control flow.
    if (!account_dispatch_work(ctx, true)) {
        chain_context_invalidated_ = true;
        return false;
    }
    return ctx.pc == return_address;
}

void Runtime::invoke_import(std::string_view library, std::uint32_t nid, AllegrexContext &ctx) {
    // PSPRECOMP_HLE_HISTOGRAM distinguishes a genuine synchronous workload from
    // a kernel-wait livelock: real translated work barely calls into the HLE,
    // while a thread spinning on an operation the host never completes shows up
    // as a huge count on one or two wait imports.
    if (hle_histogram_enabled_) ++hle_histogram_[hle_key(library, nid)];
    const auto library_it = hle_.find(library);
    const auto function_it = library_it != hle_.end()
        ? library_it->second.find(nid) : HleLibrary::const_iterator{};
    if (library_it == hle_.end() || function_it == library_it->second.end()) {
        const std::string library_name(library);
        const auto name = nids_.resolve(library_name, nid).value_or(hex32(nid));
        stop("Missing HLE import " + library_name + "::" + name);
        return;
    }
    {
        SlowHleScope slow_scope(library, nid, ctx.pc);
        function_it->second(*this, ctx);
    }
    if (!scheduled_ && !stopped_ && g_post_import_hook != nullptr) g_post_import_hook(*this, ctx);
}

AllegrexContext &Runtime::cpu() noexcept { return cpu_; }
const AllegrexContext &Runtime::cpu() const noexcept { return cpu_; }

} // namespace psprecomp
