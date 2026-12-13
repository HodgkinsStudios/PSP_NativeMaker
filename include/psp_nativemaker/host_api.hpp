#pragma once
#include "psp_nativemaker/host_api.h"
#include "psp_nativemaker/native_session.hpp"
namespace psp_nativemaker {
// Title glue must construct, link, and start a NativeSession before transfer.
// Ownership passes to the C handle, released via nm_host_api_v1::destroy.
// This factory remains C++/same-build, not a module plugin ABI.
nm_host_session* make_host_session(std::unique_ptr<NativeSession> session);
}
