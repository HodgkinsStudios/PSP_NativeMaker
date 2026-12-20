#pragma once
#include "psp_nativemaker/clock.hpp"
#include <array>
#include <functional>
#include <optional>
namespace psp_nativemaker {
class Scheduler;
// Host configuration is explicit and deterministic, never taken from private host profile data.
struct FirmwareConfig {
    std::string nickname="PSP";
    // Explicit per-profile identifier; never derive this from host identity.
    std::optional<std::array<std::uint8_t,16>> open_psid;
    // IDs 2..10: adhoc channel, WLAN power save, date, time, timezone minutes,
    // daylight savings, language, confirm button, parental lock level.
    std::array<std::int32_t,9> parameters{0,0,0,0,0,0,1,1,0};
    std::uint32_t unix_epoch_seconds=946684800; // 2000-01-01 UTC, replace at session launch.
    std::uint32_t power_status=0x10e4; // deterministic AC connected, battery present/full
    std::uint64_t suspend_idle_us=0,display_idle_us=0; // zero disables automatic host policy.
};
class Firmware {
public:
    Firmware(std::shared_ptr<VirtualClock>,FirmwareConfig,std::shared_ptr<Scheduler> scheduler={});
    void set_power_status(std::uint32_t status);
    const FirmwareConfig& config() const noexcept{return config_;}
    std::uint32_t power_locks() const noexcept{return locks_;}
    // Host may implement suspend/display dim using these deterministic queries.
    bool suspend_due()const noexcept;
    bool display_idle_due()const noexcept;
    std::uint64_t coherent_barriers()const noexcept{return barriers_;}
    std::uint32_t debug_output_bits() const noexcept{return debug_output_bits_;}
    void set_debug_input_switches(std::uint8_t bits) noexcept{debug_input_switches_=bits;}
    void install_imports(psprecomp::Runtime&,const std::shared_ptr<Firmware>&);
private:
    std::shared_ptr<VirtualClock> clock_;FirmwareConfig config_;std::uint64_t suspend_tick_{},display_tick_{},barriers_{};std::uint32_t locks_{},debug_output_bits_{};std::uint8_t debug_input_switches_{};bool volatile_locked_{};
    // OSD language/button settings are independent of persistent system preferences.
    std::uint32_t impose_language_{},impose_button_{};
    std::weak_ptr<Scheduler> scheduler_;
    std::array<std::uint32_t,16> power_callbacks_{};
    std::uint32_t register_power_callback(std::int32_t slot,std::uint32_t id);
    std::uint32_t unregister_power_callback(std::int32_t slot);
    static bool valid_parameter(unsigned,std::int32_t);
    std::uint32_t tick(std::uint32_t);
    std::uint32_t cache_barrier();
    std::optional<std::uint32_t> unix_seconds()const noexcept;
};
std::shared_ptr<Firmware> install_firmware(psprecomp::Runtime&,const std::shared_ptr<VirtualClock>&,FirmwareConfig config={},std::shared_ptr<Scheduler> scheduler={});
}
