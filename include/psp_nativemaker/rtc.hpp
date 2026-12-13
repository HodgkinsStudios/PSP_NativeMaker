#pragma once
#include "psp_nativemaker/firmware.hpp"
namespace psp_nativemaker {
// Deterministic calendar/time services; configuration matches libc time.
void install_rtc(psprecomp::Runtime&,std::shared_ptr<VirtualClock>,FirmwareConfig);
}
