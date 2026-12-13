#pragma once

#include <filesystem>
#include <cstddef>
#include <cstdint>
#include <string>

namespace psprecomp {

[[nodiscard]] std::string sha256_bytes(const std::uint8_t* data, std::size_t count);

[[nodiscard]] std::string sha256_file(const std::filesystem::path &path);

} // namespace psprecomp
