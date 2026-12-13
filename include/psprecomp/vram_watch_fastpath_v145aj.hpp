// Created by Jacob Hodgkins
// V1.45AJ: small EDRAM reads/writes can be resolved by one watched-page
// lookup.  Longer and page-crossing accesses retain the original scanner.
#pragma once
#include <cstddef>
#include <cstdint>

namespace psprecomp::v145aj {

constexpr std::size_t kPageShift = 12u;
constexpr std::size_t kPageSize = std::size_t{1} << kPageShift;

// Returns true only when this operation was handled (including an unwatched
// page). The caller MUST fall back to the original range scanner otherwise.
// The observer receives precisely the original byte offset and length; it is
// never called twice for one small, wholly in-page access.
template <typename PageBitmap, typename Observer>
inline bool dispatch_small_access(std::size_t offset, std::size_t length,
                                  std::size_t vram_size,
                                  const PageBitmap &watched_pages,
                                  Observer &&observer) noexcept {
    // All ordinary AOT single accesses have lengths 1, 2 or 4. Handle those
    // without a loop or variable division, including unaligned in-page reads.
    if (length == 0u || length > 4u || offset >= vram_size ||
        length > vram_size - offset ||
        (offset & (kPageSize - 1u)) > kPageSize - length)
        return false;
    const std::size_t page = offset >> kPageShift;
    if (page >= watched_pages.size()) return false;
    if (watched_pages[page] != 0u)
        observer(static_cast<std::uint32_t>(offset), length);
    return true;
}

} // namespace psprecomp::v145aj
