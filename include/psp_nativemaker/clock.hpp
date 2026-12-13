#pragma once
#include "psprecomp/runtime.hpp"
#include <memory>
namespace psp_nativemaker {
// Deterministic guest microsecond clock. The host/scheduler advances this at
// verified guest timing boundaries, never by reading the host wall clock.
class VirtualClock {
public:
    std::uint64_t now() const noexcept {return now_;}
    void advance(std::uint64_t elapsed);
private:
    std::uint64_t now_{};
};
std::shared_ptr<VirtualClock> install_system_clock(psprecomp::Runtime &runtime);
}
