#pragma once

#include <array>
#include <bit>
#include <bitset>
#include <functional>
#include <utility>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace psprecomp {

// Each generated AOT unit is one enormous function, and MSVC stops inlining
// into a caller that large -- measured: moving the fast paths into this header
// grew the linked image by only 2 KB, so the calls survived.  Roughly a third of
// the translated instructions are guest loads and stores, so the call has to go.
#if defined(_MSC_VER)
#define PSPRECOMP_MEMORY_FAST_PATH __forceinline
#else
#define PSPRECOMP_MEMORY_FAST_PATH inline __attribute__((always_inline))
#endif

class GuestMemory {
public:
    static constexpr std::uint32_t kVramPhysicalBase = 0x04000000u;
    static constexpr std::uint32_t kVramSize = 2u * 1024u * 1024u;
    static constexpr std::uint32_t kVramMirrorCount = 4u;
    static constexpr std::uint32_t kVramAddressSpan = kVramSize * kVramMirrorCount;
    static constexpr std::uint32_t kPhysicalBase = 0x08000000u;

    explicit GuestMemory(std::uint32_t size_bytes = 32u * 1024u * 1024u);

    // The AOT fast paths below index cached region pointers, so an instance may
    // not be relocated after construction.  Runtime owns exactly one by value
    // and never copies it; making that explicit turns a future copy into a
    // compile error instead of a dangling read.
    GuestMemory(const GuestMemory &) = delete;
    GuestMemory &operator=(const GuestMemory &) = delete;
    GuestMemory(GuestMemory &&) = delete;
    GuestMemory &operator=(GuestMemory &&) = delete;

    [[nodiscard]] std::uint32_t size() const noexcept;
    [[nodiscard]] std::uint32_t vram_size() const noexcept;
    // Allegrex uses cached/uncached MIPS aliases; this maps addresses such as
    // 0x44000000 and 0x88000000 to the physical VRAM/RAM windows.
    //
    // Inline for the same reason as the AOT fast paths below: it is one AND, and
    // Runtime::invoke_chained_call performs it on every translated guest call
    // from 234 separate translation units, where an out-of-line accessor is a
    // real call into psprecomp_core.
    [[nodiscard]] static constexpr std::uint32_t canonical(std::uint32_t address) noexcept {
        return address & 0x1FFFFFFFu;
    }
    [[nodiscard]] bool contains(std::uint32_t address, std::size_t length = 1u) const noexcept;

    // cached AOT memory view. Generated units contain hundreds to
    // thousands of guest loads/stores each. Calling the inline GuestMemory
    // accessors still asks the optimizer to rediscover ram_data_, three limits
    // and the immutable write-watch flag at every static site. Materialize those
    // values once when a unit is entered, then keep them as ordinary locals that
    // MSVC/LTCG can retain in registers across the unit's basic blocks.
    //
    // The underlying RAM/VRAM vectors never resize after construction and
    // write_watch_enabled_ is fixed by the constructor, so this view remains
    // valid across nested AOT/HLE calls. Slow/VRAM paths delegate to the owning
    // GuestMemory and preserve the original validation/watch behavior.
    class AotFastView {
    public:
        [[nodiscard]] PSPRECOMP_MEMORY_FAST_PATH std::uint8_t aot_load8(std::uint32_t address) const {
            const std::uint32_t offset = ram_offset_of_fast(address);
            if (offset <= ram_limit8_) return ram_data_[offset];
            return owner_->aot_load8_slow(address);
        }
        [[nodiscard]] PSPRECOMP_MEMORY_FAST_PATH std::uint16_t aot_load16(std::uint32_t address) const {
            const std::uint32_t offset = ram_offset_of_fast(address);
            if (offset <= ram_limit16_) return GuestMemory::read_le16(ram_data_ + offset);
            return owner_->aot_load16_slow(address);
        }
        [[nodiscard]] PSPRECOMP_MEMORY_FAST_PATH std::uint32_t aot_load32(std::uint32_t address) const {
            const std::uint32_t offset = ram_offset_of_fast(address);
            if (offset <= ram_limit32_) return GuestMemory::read_le32(ram_data_ + offset);
            return owner_->aot_load32_slow(address);
        }
        PSPRECOMP_MEMORY_FAST_PATH void aot_store8(std::uint32_t address, std::uint8_t value) const {
            const std::uint32_t offset = ram_offset_of_fast(address);
#if defined(PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH)
            if (offset <= ram_limit8_) {
#else
            if (!write_watch_enabled_ && offset <= ram_limit8_) {
#endif
                ram_data_[offset] = value;
                return;
            }
            owner_->aot_store8_slow(address, value);
        }
        PSPRECOMP_MEMORY_FAST_PATH void aot_store16(std::uint32_t address, std::uint16_t value) const {
            const std::uint32_t offset = ram_offset_of_fast(address);
#if defined(PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH)
            if (offset <= ram_limit16_) {
#else
            if (!write_watch_enabled_ && offset <= ram_limit16_) {
#endif
                GuestMemory::write_le16(ram_data_ + offset, value);
                return;
            }
            owner_->aot_store16_slow(address, value);
        }
        PSPRECOMP_MEMORY_FAST_PATH void aot_store32(std::uint32_t address, std::uint32_t value) const {
            const std::uint32_t offset = ram_offset_of_fast(address);
#if defined(PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH)
            if (offset <= ram_limit32_) {
#else
            if (!write_watch_enabled_ && offset <= ram_limit32_) {
#endif
                GuestMemory::write_le32(ram_data_ + offset, value);
                return;
            }
            owner_->aot_store32_slow(address, value);
        }

    private:
        friend class GuestMemory;
        AotFastView(GuestMemory *owner, std::uint8_t *ram_data,
                    std::uint32_t limit8, std::uint32_t limit16,
                    std::uint32_t limit32, bool write_watch) noexcept
            : owner_(owner), ram_data_(ram_data), ram_limit8_(limit8),
              ram_limit16_(limit16), ram_limit32_(limit32),
              write_watch_enabled_(write_watch) {}
        [[nodiscard]] PSPRECOMP_MEMORY_FAST_PATH static constexpr std::uint32_t ram_offset_of_fast(
            std::uint32_t address) noexcept {
            return (address & 0x1FFFFFFFu) - GuestMemory::kPhysicalBase;
        }
        GuestMemory *owner_{};
        std::uint8_t *ram_data_{};
        std::uint32_t ram_limit8_{};
        std::uint32_t ram_limit16_{};
        std::uint32_t ram_limit32_{};
        bool write_watch_enabled_{};

    };

    [[nodiscard]] PSPRECOMP_MEMORY_FAST_PATH AotFastView aot_fast_view() noexcept {
        return AotFastView(this, ram_data_, ram_limit8_, ram_limit16_, ram_limit32_,
                           write_watch_enabled_);
    }

    // Fast paths used only by statically generated AOT code. They retain
    // strict fallback behavior for invalid/cross-boundary accesses and write watches.
    //
    // These are defined inline because the generated units are separate
    // translation units linking against psprecomp_core without LTCG: an
    // out-of-line accessor turned every guest load and store into a real call,
    // and roughly a third of the translated instructions are memory accesses.
    // The inline body covers only main RAM, which is where the overwhelming
    // majority of guest traffic goes.  EDRAM, out-of-range and write-watched
    // accesses fall through to the out-of-line helpers, which keep exactly the
    // behavior these functions had when they lived entirely in the .cpp.
    [[nodiscard]] PSPRECOMP_MEMORY_FAST_PATH std::uint8_t aot_load8(std::uint32_t address) const {
        const std::uint32_t offset = ram_offset_of(address);
        if (offset <= ram_limit8_) return ram_data_[offset];
        return aot_load8_slow(address);
    }
    [[nodiscard]] PSPRECOMP_MEMORY_FAST_PATH std::uint16_t aot_load16(std::uint32_t address) const {
        const std::uint32_t offset = ram_offset_of(address);
        if (offset <= ram_limit16_) return read_le16(ram_data_ + offset);
        return aot_load16_slow(address);
    }
    [[nodiscard]] PSPRECOMP_MEMORY_FAST_PATH std::uint32_t aot_load32(std::uint32_t address) const {
        const std::uint32_t offset = ram_offset_of(address);
        if (offset <= ram_limit32_) return read_le32(ram_data_ + offset);
        return aot_load32_slow(address);
    }
    [[nodiscard]] std::uint32_t aot_load_word_left(std::uint32_t address, std::uint32_t existing) const;
    [[nodiscard]] std::uint32_t aot_load_word_right(std::uint32_t address, std::uint32_t existing) const;
    PSPRECOMP_MEMORY_FAST_PATH void aot_store8(std::uint32_t address, std::uint8_t value) {
        const std::uint32_t offset = ram_offset_of(address);
#if defined(PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH)
        if (offset <= ram_limit8_) {
#else
        if (!write_watch_enabled_ && offset <= ram_limit8_) {
#endif
            ram_data_[offset] = value;
            return;
        }
        aot_store8_slow(address, value);
    }
    PSPRECOMP_MEMORY_FAST_PATH void aot_store16(std::uint32_t address, std::uint16_t value) {
        const std::uint32_t offset = ram_offset_of(address);
#if defined(PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH)
        if (offset <= ram_limit16_) {
#else
        if (!write_watch_enabled_ && offset <= ram_limit16_) {
#endif
            write_le16(ram_data_ + offset, value);
            return;
        }
        aot_store16_slow(address, value);
    }
    PSPRECOMP_MEMORY_FAST_PATH void aot_store32(std::uint32_t address, std::uint32_t value) {
        const std::uint32_t offset = ram_offset_of(address);
#if defined(PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH)
        if (offset <= ram_limit32_) {
#else
        if (!write_watch_enabled_ && offset <= ram_limit32_) {
#endif
            write_le32(ram_data_ + offset, value);
            return;
        }
        aot_store32_slow(address, value);
    }
    void aot_store_word_left(std::uint32_t address, std::uint32_t value);
    void aot_store_word_right(std::uint32_t address, std::uint32_t value);

    // DEFLATE/LZ-style forward overlap copy. Unlike memmove, bytes written at
    // the destination become immediately available as source bytes, so a short
    // match (for example distance=1) can expand to a long repeated run.
    // Generated AOT can use this for verified overlap-aware match-copy loops such as
    // hot guest loops instead of executing one translated load/store per byte.
    void aot_copy_lz_match(std::uint32_t destination, std::uint32_t source,
                           std::uint32_t length);

    // Direct pointer to `length` contiguous bytes, or nullptr when the range is
    // not wholly inside one region.  The software rasterizer resolves the frame
    // and depth buffers once per primitive and then indexes raw memory, instead
    // of paying canonicalization plus a bounds check on every pixel.  Callers
    // must keep the range valid; nothing here is revalidated afterwards.
    [[nodiscard]] std::uint8_t *raw_pointer(std::uint32_t address, std::size_t length);
    [[nodiscard]] const std::uint8_t *raw_pointer(std::uint32_t address, std::size_t length) const;

    [[nodiscard]] std::uint8_t load8(std::uint32_t address) const;
    [[nodiscard]] std::uint16_t load16(std::uint32_t address) const;
    [[nodiscard]] std::uint32_t load32(std::uint32_t address) const;
    [[nodiscard]] std::uint32_t load_word_left(std::uint32_t address, std::uint32_t existing) const;
    [[nodiscard]] std::uint32_t load_word_right(std::uint32_t address, std::uint32_t existing) const;
    void store8(std::uint32_t address, std::uint8_t value);
    void store16(std::uint32_t address, std::uint16_t value);
    void store32(std::uint32_t address, std::uint32_t value);
    void store_word_left(std::uint32_t address, std::uint32_t value);
    void store_word_right(std::uint32_t address, std::uint32_t value);
    void memory_barrier() const noexcept;
    void copy_in(std::uint32_t address, std::span<const std::uint8_t> data);
    void copy_out(std::uint32_t address, std::span<std::uint8_t> data) const;
    void zero(std::uint32_t address, std::size_t length);

    [[nodiscard]] std::string read_c_string(std::uint32_t address, std::size_t max_length = 256u) const;
    [[nodiscard]] const std::vector<std::uint8_t> &bytes() const noexcept;
    [[nodiscard]] const std::vector<std::uint8_t> &vram_bytes() const;

    // Experimental ownership contract. No production renderer enables it yet.
    // The backend must seed complete physical pages from current CPU bytes
    // before submitting writes, then publish dirty pages before guest access.
    // Readback receives independent scratch storage; it must fill the entire
    // page or throw. It must not re-enter EDRAM APIs. Host access is serialized.
    static constexpr std::size_t kEdramPageSize = 4096;
    using EdramReadback = std::function<void(std::uint32_t, std::span<std::uint8_t>)>;
    void attach_edram_owner(EdramReadback readback);
    void detach_edram_owner(); // synchronizes first; failure retains ownership
    void mark_edram_gpu_dirty(std::uint32_t address, std::size_t length);
    void synchronize_edram() const;
    [[nodiscard]] std::size_t edram_dirty_pages() const noexcept { return edram_dirty_.count(); }
    [[nodiscard]] bool edram_owner_attached() const noexcept { return bool(edram_readback_); }
    // Typed callback identity for scoped device bridges, without exposing an
    // untracked pointer to guest memory. The returned pointer is ephemeral.
    template<class Callback> [[nodiscard]] const Callback* edram_owner_target() const noexcept {
        return edram_readback_.target<Callback>();
    }
    // Reserve a union of physical pages before issuing any GPU writes. The
    // seed callback must synchronously copy complete pages into backend storage.
    // No EDRAM CPU access or other publication is allowed while the token lives.
    // Before issuing the first possibly mutating device command, arm the token.
    // Destruction then publishes ALL reserved pages, even on submission failure;
    // readback must recover them or throw, never silently expose stale CPU bytes.
    struct EdramRange { std::uint32_t address; std::size_t length; };
    using EdramSeed = std::function<void(std::uint32_t, std::span<const std::uint8_t>)>;
    class EdramSubmission {
    public:
        EdramSubmission(const EdramSubmission &) = delete;
        EdramSubmission &operator=(const EdramSubmission &) = delete;
        EdramSubmission(EdramSubmission &&other) noexcept
            : owner_(std::exchange(other.owner_, nullptr)), pages_(other.pages_), armed_(other.armed_) {}
        EdramSubmission &operator=(EdramSubmission &&) = delete;
        ~EdramSubmission() noexcept;
        void begin_submission();
        [[nodiscard]] std::size_t page_count() const noexcept { return owner_ ? pages_.count() : 0; }
    private:
        friend class GuestMemory;
        using Pages = std::bitset<kVramSize / kEdramPageSize>;
        EdramSubmission(GuestMemory *owner, Pages pages) noexcept : owner_(owner), pages_(pages) {}
        GuestMemory *owner_;
        Pages pages_;
        bool armed_{};
    };
    // ReuseDirty is an explicit promise by the currently attached owner that
    // all already-dirty pages remain complete and authoritative on its device.
    // Clean pages are always reseeded, even after a prior readback or cancel.
    enum class EdramSeedPolicy { SynchronizeAll, ReuseDirty };
    [[nodiscard]] EdramSubmission reserve_edram_submission(std::span<const EdramRange> ranges,
                                                           const EdramSeed &seed,
                                                           EdramSeedPolicy policy = EdramSeedPolicy::SynchronizeAll);

    // Explicit opt-in for owners whose callbacks accept contiguous, page-aligned
    // spans. Access ranges are seeded; only write ranges are published dirty.
    // The caller must guarantee device commands never write outside those pages.
    [[nodiscard]] EdramSubmission reserve_edram_submission_coalesced(
        std::span<const EdramRange> access, std::span<const EdramRange> writes,
        const EdramSeed &seed, EdramSeedPolicy policy = EdramSeedPolicy::SynchronizeAll);
    // All dirty pages, with each contiguous run committed atomically after a
    // successful readback. Only call for a range-capable attached owner.
    void synchronize_edram_coalesced() const;

    // Existing unrestricted pointer APIs permanently disqualify this instance
    // from dirty ownership, since the lifetime of such a pointer is unknown.
    [[nodiscard]] bool edram_legacy_escape() const noexcept { return edram_escaped_; }
    class EdramBorrow {
    public:
        EdramBorrow(const EdramBorrow &) = delete;
        EdramBorrow &operator=(const EdramBorrow &) = delete;
        EdramBorrow(EdramBorrow &&other) noexcept
            : owner_(std::exchange(other.owner_, nullptr)), bytes_(std::exchange(other.bytes_, {})) {}
        EdramBorrow &operator=(EdramBorrow &&) = delete;
        ~EdramBorrow() { if (owner_) --owner_->edram_borrows_; }
        [[nodiscard]] std::span<std::uint8_t> bytes() const noexcept { return bytes_; }
    private:
        friend class GuestMemory;
        EdramBorrow(GuestMemory *owner, std::span<std::uint8_t> bytes) noexcept
            : owner_(owner), bytes_(bytes) { ++owner_->edram_borrows_; }
        GuestMemory *owner_;
        std::span<std::uint8_t> bytes_;
    };
    // Mutable scoped CPU borrow; no backend publication/attachment until all
    // borrows end. With no owner, invalid/noncontiguous/observed spans decline
    // with an empty lease, allowing the original scalar access path. With an
    // attached owner, invalid spans or synchronization failure throw.
    // The span must not escape the token lifetime or outlive GuestMemory.
    [[nodiscard]] EdramBorrow borrow_edram(std::uint32_t address, std::size_t length);

    // V1.34 targeted EDRAM coherence. The observer is only called for pages
    // explicitly armed with watch_vram_range(), so ordinary VRAM texture reads
    // do not pay a global callback on every byte. The callback runs before the
    // actual guest read/write, allowing a GPU backend to resolve a dirty render
    // target before the CPU consumes or modifies it.
    using VramAccessObserver = void (*)(void *user, bool write, std::uint32_t offset,
                                        std::size_t length) noexcept;
    void set_vram_access_observer(VramAccessObserver observer, void *user);
    void watch_vram_range(std::uint32_t address, std::size_t length) noexcept;
    void clear_vram_watch_ranges() noexcept;
    // Host-side GE inspection of guest VRAM is not a PSP CPU hazard.  Suppress
    // observer callbacks around renderer-internal texture/vertex reads while
    // retaining observation for actual guest/AOT memory accesses.  The depth is
    // per instance; host access to one instance must be serialized.
    void begin_vram_internal_access() const noexcept;
    void end_vram_internal_access() const noexcept;
    [[nodiscard]] std::uint8_t *vram_data();
    // A validated renderer may borrow a contiguous EDRAM span only when
    // no access observer or write watch can be bypassed. The caller must
    // serialize the draw and keep accesses within the returned span.
    [[nodiscard]] std::uint8_t *unobserved_vram_span(std::uint32_t address, std::size_t length) noexcept;

private:
    enum class Region { Vram, Ram };
    struct ResolvedAddress {
        Region region;
        std::size_t offset;
    };

    [[nodiscard]] ResolvedAddress resolve(std::uint32_t address, std::size_t length) const;
    [[nodiscard]] bool is_vram_window(std::uint32_t canonical_address) const noexcept;
    [[nodiscard]] std::size_t vram_offset(std::uint32_t canonical_address) const noexcept;
    [[nodiscard]] const std::vector<std::uint8_t> &region_bytes(Region region) const noexcept;
    [[nodiscard]] std::vector<std::uint8_t> &region_bytes(Region region) noexcept;
    void notify_vram_access(std::uint32_t canonical_address, std::size_t length, bool write) const;
    void sync_edram_range(std::uint32_t address, std::size_t length) const;
    void escape_edram() const;

    // Canonicalize and rebase in one step.  An address below kPhysicalBase --
    // EDRAM included -- wraps to a value far above any RAM size, so a single
    // unsigned compare rejects it along with every out-of-range access.
    [[nodiscard]] PSPRECOMP_MEMORY_FAST_PATH static std::uint32_t ram_offset_of(std::uint32_t address) noexcept {
        return (address & 0x1FFFFFFFu) - kPhysicalBase;
    }

    // Guest memory is little-endian, so on a little-endian host these are the
    // same bytes the previous per-byte assembly produced, in one access.
    [[nodiscard]] PSPRECOMP_MEMORY_FAST_PATH static std::uint16_t read_le16(const std::uint8_t *source) noexcept {
        std::uint16_t value{};
        std::memcpy(&value, source, sizeof(value));
        if constexpr (std::endian::native == std::endian::big)
            value = static_cast<std::uint16_t>((value >> 8u) | (value << 8u));
        return value;
    }
    [[nodiscard]] PSPRECOMP_MEMORY_FAST_PATH static std::uint32_t read_le32(const std::uint8_t *source) noexcept {
        std::uint32_t value{};
        std::memcpy(&value, source, sizeof(value));
        if constexpr (std::endian::native == std::endian::big)
            value = ((value >> 24u) & 0x000000FFu) | ((value >> 8u) & 0x0000FF00u) |
                    ((value << 8u) & 0x00FF0000u) | ((value << 24u) & 0xFF000000u);
        return value;
    }
    PSPRECOMP_MEMORY_FAST_PATH static void write_le16(std::uint8_t *destination, std::uint16_t value) noexcept {
        if constexpr (std::endian::native == std::endian::big)
            value = static_cast<std::uint16_t>((value >> 8u) | (value << 8u));
        std::memcpy(destination, &value, sizeof(value));
    }
    PSPRECOMP_MEMORY_FAST_PATH static void write_le32(std::uint8_t *destination, std::uint32_t value) noexcept {
        if constexpr (std::endian::native == std::endian::big)
            value = ((value >> 24u) & 0x000000FFu) | ((value >> 8u) & 0x0000FF00u) |
                    ((value << 8u) & 0x00FF0000u) | ((value << 24u) & 0xFF000000u);
        std::memcpy(destination, &value, sizeof(value));
    }

    [[nodiscard]] std::uint8_t aot_load8_slow(std::uint32_t address) const;
    [[nodiscard]] std::uint16_t aot_load16_slow(std::uint32_t address) const;
    [[nodiscard]] std::uint32_t aot_load32_slow(std::uint32_t address) const;
    void aot_store8_slow(std::uint32_t address, std::uint8_t value);
    void aot_store16_slow(std::uint32_t address, std::uint16_t value);
    void aot_store32_slow(std::uint32_t address, std::uint32_t value);

    mutable std::vector<std::uint8_t> vram_;
    std::vector<std::uint8_t> bytes_;
    // Cached view of bytes_ for the inline fast paths.  Neither region is ever
    // resized after construction, so these stay valid for the object's life.
    //
    // Deliberately not __restrict.  It was tried on the theory that aliasing
    // against the AllegrexContext was forcing the guest register file to spill
    // on every memory instruction: measured on the 1500-vblank route it moved
    // nothing (0.599 us/dispatch against 0.595 without it), and it is not even
    // sound here -- this pointer aliases bytes_ below, which other members of
    // this class access directly.
    std::uint8_t *ram_data_{};
    std::uint32_t ram_limit8_{};
    std::uint32_t ram_limit16_{};
    std::uint32_t ram_limit32_{};
    bool write_watch_enabled_{};
    VramAccessObserver vram_access_observer_{};
    void *vram_access_user_{};
    std::array<std::uint8_t, kVramSize / 4096> vram_watch_pages_{};
    mutable std::uint32_t vram_internal_access_depth_{};
    EdramReadback edram_readback_;
    mutable std::bitset<kVramSize / kEdramPageSize> edram_dirty_;
    mutable bool edram_syncing_{};
    mutable bool edram_escaped_{};
    bool edram_submission_active_{};
    std::size_t edram_borrows_{};

};

} // namespace psprecomp
