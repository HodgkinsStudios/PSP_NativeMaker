#pragma once
#include "psp_nativemaker/network.hpp"
namespace psp_nativemaker {
// An explicitly shared, deterministic, in-process IPv4 domain. No host sockets
// or internet. Each runtime has a unique assigned IPv4 address. All callers
// must be interleaved by the host on the same thread.
class LocalInetBus;
std::shared_ptr<LocalInetBus> make_local_inet_bus();
void install_inet(psprecomp::Runtime&,std::shared_ptr<LocalInetBus> bus={},IPv4Address address={});
}
