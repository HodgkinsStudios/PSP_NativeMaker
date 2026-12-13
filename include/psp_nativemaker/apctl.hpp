#pragma once
#include "psp_nativemaker/network.hpp"
#include <optional>
namespace psp_nativemaker {
// A host explicitly defines a virtual infrastructure profile. This is local
// control-plane state, not Wi-Fi association, DHCP, or internet connectivity.
struct VirtualAccessPoint {
    unsigned id=1;
    std::string name,ssid;
    MacAddress bssid{};
    IPv4Address ip{},mask{},gateway{},primary_dns{},secondary_dns{};
    unsigned channel=1,strength=100;
};
void install_apctl(psprecomp::Runtime&,std::shared_ptr<Scheduler> scheduler={},std::optional<VirtualAccessPoint> profile={});
}
