#pragma once
#include <array>
#include <cstdint>
namespace psprecomp {
extern std::int32_t g_runtime_thread_uid;
extern std::array<char, 64> g_runtime_thread_name;
extern std::uint32_t g_runtime_dispatch_pc;
}
