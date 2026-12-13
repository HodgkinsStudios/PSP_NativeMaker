#pragma once
#include "psp_nativemaker/display.hpp"
#include <array>
#include <istream>
#include <span>
#include <vector>
namespace psp_nativemaker {
// Host supplies raw PSP user button bits and calibrated byte-valued analog
// axes. Input is sampled on guest time, not when an import happens to poll.
struct ControllerInput {std::uint32_t buttons{};std::uint8_t x=128,y=128;};
inline constexpr std::uint32_t controller_user_buttons=0x00fff3f9u;
struct ControllerReplayEvent {std::uint64_t guest_us{};ControllerInput input;};
struct ControllerReplayStatus {std::size_t requested{},applied{};std::uint64_t last_requested_us{},last_applied_us{};};
// Text rows: guest_us buttons (decimal or 0xhex) analog_x analog_y.
// Strictly increasing timestamps, <=4096 events; '#' comments allowed.
std::vector<ControllerReplayEvent> parse_controller_replay(std::istream &);
class Controller;
// Passive scheduler events: cannot extend an already completed guest. Input
// becomes visible on normal PSP controller sampling boundaries, never by patching guest memory.
std::shared_ptr<ControllerReplayStatus> schedule_controller_replay(const std::shared_ptr<Controller>&,const std::shared_ptr<Scheduler>&,std::span<const ControllerReplayEvent>);
class Controller:public std::enable_shared_from_this<Controller> {
public:
    Controller(psprecomp::Runtime &,std::shared_ptr<VirtualClock>,std::shared_ptr<Scheduler>);
    void set_input(ControllerInput);
    void install_imports(const std::shared_ptr<Controller> &);
private:
    struct Sample {std::uint32_t timestamp{},buttons{};std::uint8_t x=128,y=128;};
    psprecomp::Runtime &rt_;
    std::shared_ptr<VirtualClock> clock_;
    std::weak_ptr<Scheduler> scheduler_;
    ControllerInput input_;
    std::array<Sample,64> history_{};unsigned write_=1,unread_=1;
    std::uint32_t cycle_{},mode_{},previous_buttons_{},make_{},break_{},press_{},release_=0xffffffffu,latch_count_{};
    std::uint64_t last_vblank_{},next_periodic_{},event_token_{},event_at_{};
    void sync();
    std::uint64_t next_sample() const;
    void arm();
    std::uint32_t set_cycle(std::uint32_t);
    std::uint32_t set_mode(std::uint32_t);
    std::optional<std::uint32_t> copy_samples(std::uint32_t address,std::uint32_t count,bool negative,bool peek);
    std::uint32_t read_samples(std::uint32_t address,std::uint32_t count,bool negative,bool peek);
    std::uint32_t latch(std::uint32_t address,bool clear);
};
std::shared_ptr<Controller> install_controller(psprecomp::Runtime &,const std::shared_ptr<VirtualClock> &,const std::shared_ptr<Scheduler> &);
}
