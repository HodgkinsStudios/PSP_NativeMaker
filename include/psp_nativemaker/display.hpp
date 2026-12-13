#pragma once
#include "psp_nativemaker/scheduler.hpp"
#include <vector>
#include <span>
namespace psp_nativemaker {
// Model-independent LCD timing shared by display and controller. The guest
// clock is measured in integer microseconds; rational frame boundaries avoid
// accumulating a rounded 16683-us period error.
struct LcdTiming {
    static constexpr std::uint64_t frame_numerator=1001000,frame_denominator=60,blank_us=770;
    static std::uint64_t vcount(std::uint64_t now) noexcept;
    static std::uint64_t start(std::uint64_t count) noexcept;
    static bool in_vblank(std::uint64_t now) noexcept;
};
struct FrameBuffer {std::uint32_t address=0x04000000,stride=512,format=3;};
class Display {
public:
    Display(psprecomp::Runtime &,std::shared_ptr<VirtualClock>,std::shared_ptr<Scheduler>);
    FrameBuffer framebuffer(bool latched=false);
    std::uint64_t frame_count() const noexcept {return LcdTiming::vcount(clock_->now());}
    // Headless, opaque RGBA8888 LCD scanout (480x272). No title-specific render.
    static constexpr std::size_t rgba_bytes=480u*272u*4u;
    std::vector<std::uint8_t> capture_rgba();
    // Write exactly rgba_bytes into caller storage, leaving any tail intact.
    void capture_rgba(std::span<std::uint8_t> destination);
    void install_imports(const std::shared_ptr<Display> &);
private:
    psprecomp::Runtime &rt_;
    std::shared_ptr<VirtualClock> clock_;
    std::weak_ptr<Scheduler> scheduler_;
    FrameBuffer current_,latched_;std::uint64_t latch_frame_{};bool pending_{},mode_set_{};
    std::uint32_t hcount_offset_{};
    void sync();
    std::uint32_t wait(std::uint32_t frames,bool cb,bool current_blank);
    std::uint32_t set_framebuffer(FrameBuffer,bool next);
    std::uint32_t current_hcount() const;
    std::uint32_t accumulated_hcount() const;
};
std::shared_ptr<Display> install_display(psprecomp::Runtime &,const std::shared_ptr<VirtualClock> &,const std::shared_ptr<Scheduler> &);
}
