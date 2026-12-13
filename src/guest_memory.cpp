#include "psprecomp/guest_memory.hpp"
#include "psprecomp/common.hpp"
#include "psprecomp/vram_watch_fastpath_v145aj.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>

namespace psprecomp {

// Declared in runtime.hpp/runtime.cpp.  guest_memory.cpp intentionally avoids
// including runtime.hpp because Runtime owns a GuestMemory instance.
std::int32_t runtime_thread_uid() noexcept;
const char *runtime_thread_name() noexcept;
std::uint32_t runtime_dispatch_pc() noexcept;

namespace {
constexpr std::size_t kVramWatchPageShift = 12u;
struct WriteWatch {
    bool enabled{};
    std::uint32_t address{};
    std::uint32_t size{4u};
};

const WriteWatch &write_watch() {
    static const WriteWatch watch = [] {
        WriteWatch result{};
        const char *text = std::getenv("PSPRECOMP_WATCH_WRITE");
        if (text == nullptr || *text == '\0') return result;
        char *end = nullptr;
        const unsigned long address = std::strtoul(text, &end, 0);
        if (end == text || *end != '\0' || address > 0xFFFFFFFFul) return result;
        result.enabled = true;
        result.address = static_cast<std::uint32_t>(address);
        if (const char *size_text = std::getenv("PSPRECOMP_WATCH_WRITE_SIZE")) {
            char *size_end = nullptr;
            const unsigned long size = std::strtoul(size_text, &size_end, 0);
            if (size_end != size_text && *size_end == '\0' && size != 0ul && size <= 0xFFFFFFFFul)
                result.size = static_cast<std::uint32_t>(size);
        }
        return result;
    }();
    return watch;
}

bool overlaps_watch(std::uint32_t address, std::size_t length) {
    const WriteWatch &watch = write_watch();
    if (!watch.enabled || length == 0u) return false;
    const std::uint32_t canonical_address = address & 0x1FFFFFFFu;
    const std::uint32_t canonical_watch = watch.address & 0x1FFFFFFFu;
    const std::uint64_t first_end = static_cast<std::uint64_t>(canonical_address) + length;
    const std::uint64_t watch_end = static_cast<std::uint64_t>(canonical_watch) + watch.size;
    return static_cast<std::uint64_t>(canonical_address) < watch_end &&
           static_cast<std::uint64_t>(canonical_watch) < first_end;
}

void log_write_watch(std::uint32_t address, std::size_t length, const char *operation,
                     std::uint64_t old_value, std::uint64_t new_value) {
    if (!overlaps_watch(address, length)) return;
    std::cerr << "[watch-write] uid=" << runtime_thread_uid()
              << " name=" << runtime_thread_name()
              << " pc=" << hex32(runtime_dispatch_pc())
              << " op=" << operation
              << " address=" << hex32(address)
              << " size=" << length
              << " old=0x" << std::hex << old_value
              << " new=0x" << new_value << std::dec << "\n";
}
}

GuestMemory::GuestMemory(std::uint32_t size_bytes)
    : vram_(kVramSize, 0u), bytes_(size_bytes, 0u), write_watch_enabled_(std::getenv("PSPRECOMP_WATCH_WRITE") != nullptr) {
    if (size_bytes != 32u * 1024u * 1024u && size_bytes != 64u * 1024u * 1024u) {
        throw Error("PSP RAM size must be 32 MiB or 64 MiB");
    }
    // Bind the inline AOT fast paths to main RAM.  bytes_ is never resized
    // afterwards, and the instance is non-copyable, so this stays valid.
    ram_data_ = bytes_.data();
    ram_limit8_ = size_bytes - 1u;
    ram_limit16_ = size_bytes - 2u;
    ram_limit32_ = size_bytes - 4u;
}

std::uint32_t GuestMemory::size() const noexcept { return static_cast<std::uint32_t>(bytes_.size()); }
std::uint32_t GuestMemory::vram_size() const noexcept { return static_cast<std::uint32_t>(vram_.size()); }

bool GuestMemory::is_vram_window(std::uint32_t canonical_address) const noexcept {
    return canonical_address >= kVramPhysicalBase &&
           canonical_address < kVramPhysicalBase + kVramAddressSpan;
}

std::size_t GuestMemory::vram_offset(std::uint32_t canonical_address) const noexcept {
    return static_cast<std::size_t>((canonical_address - kVramPhysicalBase) & (kVramSize - 1u));
}

bool GuestMemory::contains(std::uint32_t address, std::size_t length) const noexcept {
    const std::uint32_t c = canonical(address);
    // Subtract only after proving the start is in range. An untrusted size_t
    // length can otherwise wrap the 64-bit end calculation into valid RAM.
    if (is_vram_window(c))
        return length <= static_cast<std::size_t>(kVramPhysicalBase + kVramAddressSpan - c);
    if (c >= kPhysicalBase && c - kPhysicalBase <= bytes_.size())
        return length <= bytes_.size() - (c - kPhysicalBase);
    return false;
}

GuestMemory::ResolvedAddress GuestMemory::resolve(std::uint32_t address, std::size_t length) const {
    if (!contains(address, length)) {
        throw Error("Guest memory access outside PSP RAM/EDRAM at " + hex32(address));
    }
    const std::uint32_t c = canonical(address);
    if (is_vram_window(c))
        return {Region::Vram, vram_offset(c)};
    return {Region::Ram, static_cast<std::size_t>(c - kPhysicalBase)};
}

const std::vector<std::uint8_t> &GuestMemory::region_bytes(Region region) const noexcept {
    return region == Region::Vram ? vram_ : bytes_;
}
std::vector<std::uint8_t> &GuestMemory::region_bytes(Region region) noexcept {
    return region == Region::Vram ? vram_ : bytes_;
}

void GuestMemory::set_vram_access_observer(VramAccessObserver observer, void *user) {
    if (observer && (edram_readback_ || edram_borrows_)) throw Error("EDRAM owner/borrow incompatible with legacy observer");
    vram_access_observer_ = observer;
    vram_access_user_ = user;
}

void GuestMemory::clear_vram_watch_ranges() noexcept {
    vram_watch_pages_.fill(0u);
}

void GuestMemory::begin_vram_internal_access() const noexcept { ++vram_internal_access_depth_; }
void GuestMemory::end_vram_internal_access() const noexcept {
    if (vram_internal_access_depth_ != 0u) --vram_internal_access_depth_;
}

void GuestMemory::watch_vram_range(std::uint32_t address, std::size_t length) noexcept {
    if (length == 0u) return;
    const std::uint32_t c = canonical(address);
    if (!is_vram_window(c)) return;
    std::size_t offset = vram_offset(c);
    std::size_t remaining = std::min<std::size_t>(length, kVramSize);
    while (remaining != 0u) {
        const std::size_t chunk = std::min<std::size_t>(remaining, kVramSize - offset);
        const std::size_t first = offset >> kVramWatchPageShift;
        const std::size_t last = (offset + chunk - 1u) >> kVramWatchPageShift;
        for (std::size_t page = first; page <= last && page < vram_watch_pages_.size(); ++page)
            vram_watch_pages_[page] = 1u;
        remaining -= chunk;
        offset = 0u;
    }
}

namespace {
// A range within the guest EDRAM aperture may wrap across a physical mirror.
// Visit each physical page at most once even when the guest spans many mirrors.
template<class F> void edram_pages(std::uint32_t address, std::size_t length, F visit) {
    constexpr auto size = GuestMemory::kVramSize;
    constexpr auto page = GuestMemory::kEdramPageSize;
    if (!length) return;
    const auto offset = (GuestMemory::canonical(address) - GuestMemory::kVramPhysicalBase) & (size - 1u);
    const auto first = offset / page;
    const auto count = std::min<std::size_t>(size / page, (offset % page + std::min<std::size_t>(length, size) + page - 1u) / page);
    for (std::size_t i = 0; i < count; ++i) visit((first + i) % (size / page));
}
}
void GuestMemory::attach_edram_owner(EdramReadback readback) {
    if (!readback || edram_readback_ || edram_escaped_ || edram_borrows_ ||
        vram_access_observer_ || write_watch_enabled_ || edram_syncing_ || edram_submission_active_)
        throw Error("EDRAM owner attachment is unsafe");
    edram_readback_ = std::move(readback);
}
void GuestMemory::detach_edram_owner() {
    if (edram_borrows_ || edram_syncing_ || edram_submission_active_) throw Error("EDRAM owner is busy");
    synchronize_edram();
    edram_readback_ = {};
}
void GuestMemory::mark_edram_gpu_dirty(std::uint32_t address, std::size_t length) {
    if (!edram_readback_ || edram_escaped_ || edram_borrows_ || edram_syncing_ || edram_submission_active_ ||
        !is_vram_window(canonical(address)) || !contains(address, length))
        throw Error("EDRAM dirty publication is unsafe");
    edram_pages(address, length, [&](std::size_t page) { edram_dirty_.set(page); });
}
GuestMemory::EdramSubmission::~EdramSubmission() noexcept {
    if (!owner_) return;
    if (armed_) owner_->edram_dirty_ |= pages_;
    owner_->edram_submission_active_ = false;
}
void GuestMemory::EdramSubmission::begin_submission() {
    if (!owner_ || armed_) throw Error("Invalid EDRAM submission transition");
    armed_ = true;
}
GuestMemory::EdramSubmission GuestMemory::reserve_edram_submission(
    std::span<const EdramRange> ranges, const EdramSeed &seed, EdramSeedPolicy policy) {
    if (policy != EdramSeedPolicy::SynchronizeAll && policy != EdramSeedPolicy::ReuseDirty)
        throw Error("Invalid EDRAM seed policy");
    if (!seed || !edram_readback_ || edram_escaped_ || edram_borrows_ ||
        edram_syncing_ || edram_submission_active_ || ranges.empty())
        throw Error("EDRAM submission reservation is unsafe");
    EdramSubmission::Pages pages;
    for (const auto &range : ranges) {
        if (!range.length || !is_vram_window(canonical(range.address)) ||
            !contains(range.address, range.length))
            throw Error("Invalid EDRAM submission range");
        edram_pages(range.address, range.length, [&](std::size_t p) { pages.set(p); });
    }
    // Resolve old dirty contents before seeding; failure leaves the remaining
    // pages dirty and no new submission token exists.
    if (policy == EdramSeedPolicy::SynchronizeAll)
    for (std::size_t p = 0; p < pages.size(); ++p)
        if (pages.test(p) && edram_dirty_.test(p))
            sync_edram_range(kVramPhysicalBase + static_cast<std::uint32_t>(p * kEdramPageSize), kEdramPageSize);
    edram_submission_active_ = true;
    try {
        for (std::size_t p = 0; p < pages.size(); ++p) if (pages.test(p)) {
            if (policy == EdramSeedPolicy::ReuseDirty && edram_dirty_.test(p)) continue;
            const auto offset = p * kEdramPageSize;
            // Copy into independent scratch so a callback cannot retain a live
            // CPU EDRAM address. The span is valid only during this callback.
            std::array<std::uint8_t, kEdramPageSize> scratch;
            std::copy_n(vram_.data() + offset, kEdramPageSize, scratch.data());
            seed(static_cast<std::uint32_t>(offset), scratch);
        }
    } catch (...) { edram_submission_active_ = false; throw; }
    return EdramSubmission(this, pages);
}
GuestMemory::EdramSubmission GuestMemory::reserve_edram_submission_coalesced(
    std::span<const EdramRange> access, std::span<const EdramRange> writes,
    const EdramSeed &seed, EdramSeedPolicy policy) {
    if (policy != EdramSeedPolicy::SynchronizeAll && policy != EdramSeedPolicy::ReuseDirty)
        throw Error("Invalid EDRAM seed policy");
    if (!seed || !edram_readback_ || edram_escaped_ || edram_borrows_ ||
        edram_syncing_ || edram_submission_active_ || access.empty())
        throw Error("EDRAM submission reservation is unsafe");
    auto pages_for = [&](std::span<const EdramRange> ranges) {
        EdramSubmission::Pages pages;
        for (const auto &range : ranges) {
            if (!range.length || !is_vram_window(canonical(range.address)) || !contains(range.address, range.length))
                throw Error("Invalid EDRAM submission range");
            edram_pages(range.address, range.length, [&](std::size_t p) { pages.set(p); });
        }
        return pages;
    };
    const auto pages = pages_for(access), dirty = pages_for(writes);
    if ((dirty & ~pages).any()) throw Error("EDRAM writes outside reserved access pages");
    if (policy == EdramSeedPolicy::SynchronizeAll)
        for (std::size_t p = 0; p < pages.size(); ++p)
            if (pages.test(p) && edram_dirty_.test(p))
                sync_edram_range(kVramPhysicalBase + static_cast<std::uint32_t>(p * kEdramPageSize), kEdramPageSize);
    const auto needed = pages & ~edram_dirty_;
    edram_submission_active_ = true;
    try {
        std::vector<std::uint8_t> scratch;
        for (std::size_t p = 0; p < needed.size();) {
            if (!needed.test(p)) { ++p; continue; }
            const auto start = p++;
            while (p < needed.size() && needed.test(p)) ++p;
            const auto offset = start * kEdramPageSize, length = (p - start) * kEdramPageSize;
            scratch.assign(vram_.data() + offset, vram_.data() + offset + length);
            seed(static_cast<std::uint32_t>(offset), scratch);
        }
    } catch (...) { edram_submission_active_ = false; throw; }
    return EdramSubmission(this, dirty);
}
void GuestMemory::synchronize_edram_coalesced() const {
    if (!edram_readback_) return;
    if (edram_syncing_ || edram_submission_active_ || edram_borrows_) throw Error("EDRAM owner is busy");
    if (edram_dirty_.none()) return;
    struct Guard { bool &flag; ~Guard() { flag = false; } } guard{edram_syncing_};
    edram_syncing_ = true;
    std::vector<std::uint8_t> scratch;
    for (std::size_t p = 0; p < edram_dirty_.size();) {
        if (!edram_dirty_.test(p)) { ++p; continue; }
        const auto start = p++;
        while (p < edram_dirty_.size() && edram_dirty_.test(p)) ++p;
        const auto offset = start * kEdramPageSize, length = (p - start) * kEdramPageSize;
        scratch.resize(length);
        edram_readback_(static_cast<std::uint32_t>(offset), scratch);
        std::copy(scratch.begin(), scratch.end(), vram_.data() + offset);
        for (auto i = start; i < p; ++i) edram_dirty_.reset(i);
    }
}
void GuestMemory::sync_edram_range(std::uint32_t address, std::size_t length) const {
    if (!edram_readback_) return;
    if (edram_submission_active_) throw Error("EDRAM access during reserved GPU submission");
    if (edram_syncing_) throw Error("Recursive EDRAM readback");
    if (!contains(address, length)) throw Error("EDRAM access outside aperture");
    if (edram_dirty_.none()) return;
    struct Guard { bool &flag; ~Guard() { flag = false; } } guard{edram_syncing_};
    edram_syncing_ = true;
    edram_pages(address, length, [&](std::size_t page) {
        if (!edram_dirty_.test(page)) return;
        // Never let a failing backend partially overwrite authoritative CPU bytes.
        std::array<std::uint8_t, kEdramPageSize> scratch{};
        const auto offset = page * kEdramPageSize;
        edram_readback_(static_cast<std::uint32_t>(offset), scratch);
        std::copy(scratch.begin(), scratch.end(), vram_.begin() + static_cast<std::ptrdiff_t>(offset));
        edram_dirty_.reset(page);
    });
}
void GuestMemory::synchronize_edram() const { sync_edram_range(kVramPhysicalBase, kVramSize); }
void GuestMemory::escape_edram() const {
    // Synchronize everything, not just the requested span: legacy pointers
    // have no tracked lifetime and a later publication cannot be allowed.
    synchronize_edram();
    edram_escaped_ = true;
}
GuestMemory::EdramBorrow GuestMemory::borrow_edram(std::uint32_t address, std::size_t length) {
    const auto c = canonical(address);
    const bool valid = length && is_vram_window(c) && contains(address, length) &&
                       length <= vram_.size() - vram_offset(c);
    if (!edram_readback_) {
        // Same conservative eligibility as the old unobserved pointer API,
        // but a scoped token does not permanently mark memory as escaped.
        // An empty lease is a normal decline; the caller uses scalar access.
        if (!valid || vram_access_observer_ || write_watch_enabled_)
            return EdramBorrow(this, {});
        return EdramBorrow(this, {vram_.data() + vram_offset(c), length});
    }
    if (edram_escaped_ || !valid) throw Error("Invalid scoped EDRAM borrow");
    sync_edram_range(c, length);
    return EdramBorrow(this, {vram_.data() + vram_offset(c), length});
}

void GuestMemory::notify_vram_access(std::uint32_t canonical_address, std::size_t length, bool write) const {
    // Unlike the old observational callback, ownership synchronization is not
    // page-watch gated or suppressed by renderer-internal access scopes.
    if (edram_readback_ && length && is_vram_window(canonical_address))
        sync_edram_range(canonical_address, length);
    if (vram_internal_access_depth_ != 0u ||
        vram_access_observer_ == nullptr || length == 0u || !is_vram_window(canonical_address)) return;
    std::size_t offset = vram_offset(canonical_address);
    // V1.45AJ: on Experimental GL, millions of scalar PSP VRAM accesses can
    // reach this observer. All in-page 1/2/4-byte accesses are exactly one
    // watched-page lookup; preserve the full scanner for crossings/wrap/bulk.
    if (v145aj::dispatch_small_access(offset, length, kVramSize, vram_watch_pages_,
        [&](std::uint32_t at, std::size_t bytes) noexcept {
            vram_access_observer_(vram_access_user_, write, at, bytes);
        })) return;
    std::size_t remaining = std::min<std::size_t>(length, kVramSize);
    while (remaining != 0u) {
        const std::size_t chunk = std::min<std::size_t>(remaining, kVramSize - offset);
        const std::size_t first = offset >> kVramWatchPageShift;
        const std::size_t last = (offset + chunk - 1u) >> kVramWatchPageShift;
        bool watched = false;
        for (std::size_t page = first; page <= last && page < vram_watch_pages_.size(); ++page) {
            if (vram_watch_pages_[page] != 0u) { watched = true; break; }
        }
        if (watched) vram_access_observer_(vram_access_user_, write, static_cast<std::uint32_t>(offset), chunk);
        remaining -= chunk;
        offset = 0u;
    }
}

std::uint8_t *GuestMemory::vram_data() { escape_edram(); return vram_.data(); }
std::uint8_t *GuestMemory::unobserved_vram_span(std::uint32_t address, std::size_t length) noexcept {
    const auto c=canonical(address);
    if(edram_readback_ || vram_access_observer_ || write_watch_enabled_ || !length || !is_vram_window(c))return nullptr;
    const auto offset=vram_offset(c);
    if(length>vram_.size()-offset)return nullptr;
    edram_escaped_ = true;
    return vram_.data()+offset;
}

// The `_slow` bodies below are the original aot_* implementations, reached only
// when the inline main-RAM fast path in the header declines the access: EDRAM,
// an out-of-range address, a region-crossing width, or an armed write watch.
std::uint8_t GuestMemory::aot_load8_slow(std::uint32_t address) const {
    const std::uint32_t c = canonical(address);
    if (is_vram_window(c)) { notify_vram_access(c, 1u, false); return vram_[vram_offset(c)]; }
    if (c >= kPhysicalBase && c - kPhysicalBase < bytes_.size())
        return bytes_[static_cast<std::size_t>(c - kPhysicalBase)];
    return load8(address);
}

std::uint16_t GuestMemory::aot_load16_slow(std::uint32_t address) const {
    const std::uint32_t c = canonical(address);
    if (is_vram_window(c)) {
        notify_vram_access(c, 2u, false);
        const std::size_t offset = vram_offset(c);
        if (offset + 2u <= vram_.size())
            return static_cast<std::uint16_t>(vram_[offset]) |
                   static_cast<std::uint16_t>(static_cast<std::uint16_t>(vram_[offset + 1u]) << 8u);
    } else if (c >= kPhysicalBase) {
        const std::size_t offset = static_cast<std::size_t>(c - kPhysicalBase);
        if (offset + 2u <= bytes_.size())
            return static_cast<std::uint16_t>(bytes_[offset]) |
                   static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes_[offset + 1u]) << 8u);
    }
    return load16(address);
}

std::uint32_t GuestMemory::aot_load32_slow(std::uint32_t address) const {
    const std::uint32_t c = canonical(address);
    const std::vector<std::uint8_t> *data = nullptr;
    std::size_t offset = 0u;
    if (is_vram_window(c)) {
        notify_vram_access(c, 4u, false);
        data = &vram_;
        offset = vram_offset(c);
    } else if (c >= kPhysicalBase) {
        data = &bytes_;
        offset = static_cast<std::size_t>(c - kPhysicalBase);
    }
    if (data != nullptr && offset + 4u <= data->size()) {
        return static_cast<std::uint32_t>((*data)[offset]) |
               (static_cast<std::uint32_t>((*data)[offset + 1u]) << 8u) |
               (static_cast<std::uint32_t>((*data)[offset + 2u]) << 16u) |
               (static_cast<std::uint32_t>((*data)[offset + 3u]) << 24u);
    }
    return load32(address);
}

std::uint32_t GuestMemory::aot_load_word_left(std::uint32_t address, std::uint32_t existing) const {
    const std::uint32_t shift = (address & 3u) * 8u;
    const std::uint32_t memory_word = aot_load32(address & ~3u);
    return (existing & (0x00FFFFFFu >> shift)) | (memory_word << (24u - shift));
}
std::uint32_t GuestMemory::aot_load_word_right(std::uint32_t address, std::uint32_t existing) const {
    const std::uint32_t shift = (address & 3u) * 8u;
    const std::uint32_t memory_word = aot_load32(address & ~3u);
    return (existing & (0xFFFFFF00u << (24u - shift))) | (memory_word >> shift);
}

void GuestMemory::aot_store8_slow(std::uint32_t address, std::uint8_t value) {
    if (write_watch_enabled_) { store8(address, value); return; }
    const std::uint32_t c = canonical(address);
    if (is_vram_window(c)) { notify_vram_access(c, 1u, true); vram_[vram_offset(c)] = value; return; }
    if (c >= kPhysicalBase && c - kPhysicalBase < bytes_.size()) {
        bytes_[static_cast<std::size_t>(c - kPhysicalBase)] = value;
        return;
    }
    store8(address, value);
}
void GuestMemory::aot_store16_slow(std::uint32_t address, std::uint16_t value) {
    if (write_watch_enabled_) { store16(address, value); return; }
    const std::uint32_t c = canonical(address);
    std::vector<std::uint8_t> *data = nullptr;
    std::size_t offset = 0u;
    if (is_vram_window(c)) { notify_vram_access(c, 2u, true); data = &vram_; offset = vram_offset(c); }
    else if (c >= kPhysicalBase) { data = &bytes_; offset = static_cast<std::size_t>(c - kPhysicalBase); }
    if (data != nullptr && offset + 2u <= data->size()) {
        (*data)[offset] = static_cast<std::uint8_t>(value & 0xFFu);
        (*data)[offset + 1u] = static_cast<std::uint8_t>((value >> 8u) & 0xFFu);
        return;
    }
    store16(address, value);
}
void GuestMemory::aot_store32_slow(std::uint32_t address, std::uint32_t value) {
    if (write_watch_enabled_) { store32(address, value); return; }
    const std::uint32_t c = canonical(address);
    std::vector<std::uint8_t> *data = nullptr;
    std::size_t offset = 0u;
    if (is_vram_window(c)) { notify_vram_access(c, 4u, true); data = &vram_; offset = vram_offset(c); }
    else if (c >= kPhysicalBase) { data = &bytes_; offset = static_cast<std::size_t>(c - kPhysicalBase); }
    if (data != nullptr && offset + 4u <= data->size()) {
        (*data)[offset] = static_cast<std::uint8_t>(value & 0xFFu);
        (*data)[offset + 1u] = static_cast<std::uint8_t>((value >> 8u) & 0xFFu);
        (*data)[offset + 2u] = static_cast<std::uint8_t>((value >> 16u) & 0xFFu);
        (*data)[offset + 3u] = static_cast<std::uint8_t>((value >> 24u) & 0xFFu);
        return;
    }
    store32(address, value);
}
void GuestMemory::aot_store_word_left(std::uint32_t address, std::uint32_t value) {
    const std::uint32_t shift = (address & 3u) * 8u;
    const std::uint32_t aligned = address & ~3u;
    const std::uint32_t memory_word = aot_load32(aligned);
    aot_store32(aligned, (value >> (24u - shift)) | (memory_word & (0xFFFFFF00u << shift)));
}
void GuestMemory::aot_store_word_right(std::uint32_t address, std::uint32_t value) {
    const std::uint32_t shift = (address & 3u) * 8u;
    const std::uint32_t aligned = address & ~3u;
    const std::uint32_t memory_word = aot_load32(aligned);
    aot_store32(aligned, (value << shift) | (memory_word & (0x00FFFFFFu >> (24u - shift))));
}

void GuestMemory::aot_copy_lz_match(std::uint32_t destination, std::uint32_t source,
                                    std::uint32_t length) {
    if (length == 0u) return;

    const std::uint32_t canonical_destination = canonical(destination);
    const std::uint32_t canonical_source = canonical(source);
    if (canonical_source >= canonical_destination)
        throw Error("Invalid forward LZ match from " + hex32(source) + " to " + hex32(destination));

    // Write watches and mirrored EDRAM boundaries need the ordinary accessors
    // so every byte retains the same observability and wrapping behavior.
    const auto bytewise_copy = [&] {
        for (std::uint32_t index = 0u; index < length; ++index)
            aot_store8(destination + index, aot_load8(source + index));
    };
    if (write_watch_enabled_) {
        bytewise_copy();
        return;
    }

    const ResolvedAddress destination_resolved = resolve(destination, length);
    const ResolvedAddress source_resolved = resolve(source, length);
    if (destination_resolved.region != source_resolved.region ||
        (destination_resolved.region == Region::Vram && (edram_readback_ || vram_access_observer_))) {
        bytewise_copy();
        return;
    }

    auto &data = region_bytes(destination_resolved.region);
    if (destination_resolved.offset + length > data.size() ||
        source_resolved.offset + length > data.size() ||
        source_resolved.offset >= destination_resolved.offset) {
        bytewise_copy();
        return;
    }

    const std::size_t destination_offset = destination_resolved.offset;
    const std::size_t source_offset = source_resolved.offset;
    const std::size_t total = static_cast<std::size_t>(length);
    const std::size_t distance = destination_offset - source_offset;

    // Seed one full match-distance (or the entire short copy), then duplicate
    // the already produced prefix in geometrically growing non-overlapping
    // chunks. This is equivalent to the guest's forward byte loop, including
    // distance=1 runs, but completes in O(log(length)) host copies.
    std::size_t copied = std::min(distance, total);
    std::memcpy(data.data() + destination_offset, data.data() + source_offset, copied);
    while (copied < total) {
        const std::size_t chunk = std::min(copied, total - copied);
        std::memcpy(data.data() + destination_offset + copied, data.data() + destination_offset, chunk);
        copied += chunk;
    }
}

std::uint8_t *GuestMemory::raw_pointer(std::uint32_t address, std::size_t length) {
    const std::uint32_t c = canonical(address);
    if (is_vram_window(c)) {
        const std::size_t offset = vram_offset(c);
        // A mutable raw pointer is only a pointer *resolution*, not proof that
        // the caller will write.  Treating it as a write created false VRAM
        // hazards in the GE setup path (which resolves software framebuffer
        // pointers even when authoritative OpenGL suppresses CPU rasterization).
        // Actual guest/AOT stores and copy-in operations notify explicitly.
        if (length <= vram_.size() - offset) { escape_edram(); return vram_.data() + offset; }
        return nullptr;
    }
    if (c < kPhysicalBase) return nullptr;
    const std::size_t offset = static_cast<std::size_t>(c - kPhysicalBase);
    if (offset <= bytes_.size() && length <= bytes_.size() - offset) return bytes_.data() + offset;
    return nullptr;
}

const std::uint8_t *GuestMemory::raw_pointer(std::uint32_t address, std::size_t length) const {
    const std::uint32_t c = canonical(address);
    if (is_vram_window(c)) {
        const std::size_t offset = vram_offset(c);
        // A run that would wrap past the end of the 2 MiB EDRAM image is not
        // contiguous in host memory even though it is legal in guest space.
        if (length <= vram_.size() - offset) { escape_edram(); notify_vram_access(c, length, false); return vram_.data() + offset; }
        return nullptr;
    }
    if (c < kPhysicalBase) return nullptr;
    const std::size_t offset = static_cast<std::size_t>(c - kPhysicalBase);
    if (offset <= bytes_.size() && length <= bytes_.size() - offset) return bytes_.data() + offset;
    return nullptr;
}

std::uint8_t GuestMemory::load8(std::uint32_t address) const {
    const std::uint32_t c = canonical(address);
    notify_vram_access(c, 1u, false);
    const auto r = resolve(address, 1u);
    return region_bytes(r.region)[r.offset];
}
std::uint16_t GuestMemory::load16(std::uint32_t address) const {
    const std::uint32_t c = canonical(address);
    notify_vram_access(c, 2u, false);
    const auto r0 = resolve(address, 1u);
    const auto r1 = resolve(address + 1u, 1u);
    return static_cast<std::uint16_t>(region_bytes(r0.region)[r0.offset]) |
           static_cast<std::uint16_t>(static_cast<std::uint16_t>(region_bytes(r1.region)[r1.offset]) << 8u);
}
std::uint32_t GuestMemory::load32(std::uint32_t address) const {
    const std::uint32_t c = canonical(address);
    notify_vram_access(c, 4u, false);
    std::uint32_t value = 0u;
    for (std::uint32_t i = 0u; i < 4u; ++i) {
        const auto r = resolve(address + i, 1u);
        value |= static_cast<std::uint32_t>(region_bytes(r.region)[r.offset]) << (i * 8u);
    }
    return value;
}
std::uint32_t GuestMemory::load_word_left(std::uint32_t address, std::uint32_t existing) const {
    const std::uint32_t shift = (address & 3u) * 8u;
    const std::uint32_t memory_word = load32(address & ~3u);
    return (existing & (0x00FFFFFFu >> shift)) | (memory_word << (24u - shift));
}
std::uint32_t GuestMemory::load_word_right(std::uint32_t address, std::uint32_t existing) const {
    const std::uint32_t shift = (address & 3u) * 8u;
    const std::uint32_t memory_word = load32(address & ~3u);
    return (existing & (0xFFFFFF00u << (24u - shift))) | (memory_word >> shift);
}
void GuestMemory::store8(std::uint32_t address, std::uint8_t value) {
    const std::uint32_t c = canonical(address);
    notify_vram_access(c, 1u, true);
    const auto r = resolve(address, 1u);
    auto &data = region_bytes(r.region);
    const std::uint8_t old = data[r.offset];
    log_write_watch(address, 1u, "store8", old, value);
    data[r.offset] = value;
}
void GuestMemory::store16(std::uint32_t address, std::uint16_t value) {
    const std::uint32_t c = canonical(address);
    notify_vram_access(c, 2u, true);
    std::uint16_t old = 0u;
    for (std::uint32_t i = 0u; i < 2u; ++i) {
        const auto r = resolve(address + i, 1u);
        old = static_cast<std::uint16_t>(old | static_cast<std::uint16_t>(static_cast<std::uint16_t>(region_bytes(r.region)[r.offset]) << (i * 8u)));
    }
    log_write_watch(address, 2u, "store16", old, value);
    for (std::uint32_t i = 0u; i < 2u; ++i) {
        const auto r = resolve(address + i, 1u);
        region_bytes(r.region)[r.offset] = static_cast<std::uint8_t>(value >> (i * 8u));
    }
}
void GuestMemory::store32(std::uint32_t address, std::uint32_t value) {
    const std::uint32_t c = canonical(address);
    notify_vram_access(c, 4u, true);
    std::uint32_t old = 0u;
    for (std::uint32_t i = 0u; i < 4u; ++i) {
        const auto r = resolve(address + i, 1u);
        old |= static_cast<std::uint32_t>(region_bytes(r.region)[r.offset]) << (i * 8u);
    }
    log_write_watch(address, 4u, "store32", old, value);
    for (std::uint32_t i = 0u; i < 4u; ++i) {
        const auto r = resolve(address + i, 1u);
        region_bytes(r.region)[r.offset] = static_cast<std::uint8_t>(value >> (i * 8u));
    }
}
void GuestMemory::store_word_left(std::uint32_t address, std::uint32_t value) {
    const std::uint32_t shift = (address & 3u) * 8u;
    const std::uint32_t aligned = address & ~3u;
    const std::uint32_t memory_word = load32(aligned);
    store32(aligned, (value >> (24u - shift)) | (memory_word & (0xFFFFFF00u << shift)));
}
void GuestMemory::store_word_right(std::uint32_t address, std::uint32_t value) {
    const std::uint32_t shift = (address & 3u) * 8u;
    const std::uint32_t aligned = address & ~3u;
    const std::uint32_t memory_word = load32(aligned);
    store32(aligned, (value << shift) | (memory_word & (0x00FFFFFFu >> (24u - shift))));
}
void GuestMemory::memory_barrier() const noexcept {
    std::atomic_thread_fence(std::memory_order_seq_cst);
}
void GuestMemory::copy_in(std::uint32_t address, std::span<const std::uint8_t> source) {
    if (!contains(address, source.size()))
        throw Error("Guest memory access outside PSP RAM/EDRAM at " + hex32(address));
    log_write_watch(address, source.size(), "copy_in", 0u, 0u);
    notify_vram_access(canonical(address), source.size(), true);
    std::size_t copied = 0u;
    while (copied < source.size()) {
        const std::uint32_t current = address + static_cast<std::uint32_t>(copied);
        const auto r = resolve(current, 1u);
        auto &data = region_bytes(r.region);
        const std::size_t chunk = std::min(source.size() - copied, data.size() - r.offset);
        std::copy_n(source.begin() + static_cast<std::ptrdiff_t>(copied), chunk,
                    data.begin() + static_cast<std::ptrdiff_t>(r.offset));
        copied += chunk;
    }
}
void GuestMemory::copy_out(std::uint32_t address, std::span<std::uint8_t> destination) const {
    if (!contains(address, destination.size()))
        throw Error("Guest memory access outside PSP RAM/EDRAM at " + hex32(address));
    notify_vram_access(canonical(address), destination.size(), false);
    std::size_t copied = 0u;
    while (copied < destination.size()) {
        const std::uint32_t current = address + static_cast<std::uint32_t>(copied);
        const auto r = resolve(current, 1u);
        const auto &data = region_bytes(r.region);
        const std::size_t chunk = std::min(destination.size() - copied, data.size() - r.offset);
        std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(r.offset), chunk,
                    destination.begin() + static_cast<std::ptrdiff_t>(copied));
        copied += chunk;
    }
}
void GuestMemory::zero(std::uint32_t address, std::size_t length) {
    if (!contains(address, length))
        throw Error("Guest memory access outside PSP RAM/EDRAM at " + hex32(address));
    log_write_watch(address, length, "zero", 0u, 0u);
    notify_vram_access(canonical(address), length, true);
    std::size_t cleared = 0u;
    while (cleared < length) {
        const std::uint32_t current = address + static_cast<std::uint32_t>(cleared);
        const auto r = resolve(current, 1u);
        auto &data = region_bytes(r.region);
        const std::size_t chunk = std::min(length - cleared, data.size() - r.offset);
        std::fill_n(data.begin() + static_cast<std::ptrdiff_t>(r.offset), chunk, 0u);
        cleared += chunk;
    }
}
std::string GuestMemory::read_c_string(std::uint32_t address, std::size_t max_length) const {
    std::string out;
    out.reserve(std::min<std::size_t>(max_length, 64u));
    for (std::size_t i = 0; i < max_length; ++i) {
        const char ch = static_cast<char>(load8(address + static_cast<std::uint32_t>(i)));
        if (ch == '\0') return out;
        out.push_back(ch);
    }
    throw Error("Unterminated guest string at " + hex32(address));
}
const std::vector<std::uint8_t> &GuestMemory::bytes() const noexcept { return bytes_; }
const std::vector<std::uint8_t> &GuestMemory::vram_bytes() const { escape_edram(); return vram_; }

} // namespace psprecomp
