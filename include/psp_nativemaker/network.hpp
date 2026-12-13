#pragma once
#include "psprecomp/runtime.hpp"
#include <array>
#include <memory>
#include <map>
#include <string>
namespace psp_nativemaker {
using MacAddress=std::array<std::uint8_t,6>;
// In-process deterministic transport. No host sockets, discovery or internet.
// Share one bus only among explicitly connected runtimes, on one host thread.
class LocalAdhocBus;
class Scheduler;
std::shared_ptr<LocalAdhocBus> make_local_adhoc_bus();
using IPv4Address=std::array<std::uint8_t,4>;
// Explicit deterministic name records. No host DNS or network access.
using ResolverRecords=std::map<std::string,IPv4Address>;
// Without an explicit bus and unicast MAC, networking is unavailable.
void install_network(psprecomp::Runtime&,std::shared_ptr<LocalAdhocBus> bus={},MacAddress mac={},ResolverRecords records={},std::shared_ptr<Scheduler> scheduler={});
}
