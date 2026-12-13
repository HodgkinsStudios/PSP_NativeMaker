#pragma once
#include "psp_nativemaker/scheduler.hpp"
#include <deque>
#include <vector>
namespace psp_nativemaker {
// Experimental deterministic 44.1 kHz signed PCM mixer. All calls are made
// on the scheduler host thread. Host audio sinks consume interleaved samples.
class Audio : public std::enable_shared_from_this<Audio> {
public:
    static constexpr unsigned sample_rate=44100,channel_count=8,history_frames=44100;
    Audio(psprecomp::Runtime &,std::shared_ptr<VirtualClock>,std::shared_ptr<Scheduler>);
    void install_imports(const std::shared_ptr<Audio> &);
    std::vector<std::int16_t> drain_pcm();
    std::uint64_t dropped_frames() const noexcept {return dropped_;}
private:
    struct Channel {bool reserved{};std::uint32_t length{},format{},left=0x8000,right=0x8000;std::uint64_t generation{},start{},event{};std::vector<std::int16_t> pcm;};
    psprecomp::Runtime &rt_;std::shared_ptr<VirtualClock> clock_;std::weak_ptr<Scheduler> scheduler_;
    std::array<Channel,channel_count> channels_{};
    struct SrcBuffer {std::uint64_t start{};std::vector<std::int16_t> pcm;};
    struct SrcChannel {bool reserved{},completion{};std::uint32_t length{},rate=44100,remainder{};std::uint64_t generation{},event{};std::deque<SrcBuffer> buffers;} src_;
    std::uint32_t src_reserve(std::uint32_t,std::uint32_t,std::uint32_t);
    std::uint32_t src_release();
    std::uint32_t src_length(std::uint32_t);
    std::uint32_t src_remaining();
    std::uint32_t src_output(std::uint32_t,std::uint32_t);
    void src_schedule();std::uint64_t cursor_{},dropped_{};std::deque<std::int16_t> history_;
    static std::uint64_t frame_at(std::uint64_t) noexcept;
    static std::uint64_t deadline(std::uint64_t) noexcept;
    void sync();
    std::uint32_t reserve(std::uint32_t,std::uint32_t,std::uint32_t);
    std::uint32_t release(std::uint32_t);
    std::uint32_t configure(std::uint32_t,std::uint32_t,unsigned);
    std::uint32_t volume(std::uint32_t,std::uint32_t,std::uint32_t);
    std::uint32_t remaining(std::uint32_t);
    std::uint32_t output(std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,bool);
    std::uint32_t enqueue(unsigned,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
};
std::shared_ptr<Audio> install_audio(psprecomp::Runtime &,const std::shared_ptr<VirtualClock> &,const std::shared_ptr<Scheduler> &);
}
