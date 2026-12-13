#pragma once
#include "psprecomp/runtime.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace psprecomp {
// Opt-in, thread-local diagnostic scope for exactly one scheduled Runtime.
// Counts every executed native dispatch, samples inclusive function host time.
// No guest state or scheduling decisions depend on the clock or samples.
class ScheduledDispatchProfile {
public:
    struct Bucket {
        std::uint32_t first_pc{};
        std::string name;
        std::uint64_t samples{}, host_ns{}, guest_blocks{}, failures{};
    };
    explicit ScheduledDispatchProfile(Runtime &runtime, unsigned rate=32)
        : runtime_(&runtime), rate_(rate) {
        if (!rate || rate > 1024 || (rate & (rate-1)) || active_)
            throw std::invalid_argument("Invalid or nested scheduled profile scope");
        buckets_.reserve(256);
        active_=this;
    }
    ~ScheduledDispatchProfile(){active_=nullptr;}
    ScheduledDispatchProfile(const ScheduledDispatchProfile&)=delete;
    ScheduledDispatchProfile& operator=(const ScheduledDispatchProfile&)=delete;
    static ScheduledDispatchProfile *for_runtime(const Runtime &runtime) noexcept {
        return active_ && active_->runtime_==&runtime ? active_ : nullptr;
    }
    bool select() noexcept {
        ++dispatches_;
        // Avoid phase-lock with recurring guest loops and deterministic slice cadence.
        random_^=random_<<13; random_^=random_>>17; random_^=random_<<5;
        return (random_ & (rate_-1))==0;
    }
    void link() noexcept {++links_;}
    Bucket &bucket(Runtime::RecompiledFunction fn, std::uint32_t pc, std::string_view name) {
        if (auto i=buckets_.find(fn);i!=buckets_.end()) return i->second;
        // Bound diagnostic allocation even if a title registers many native functions.
        if(buckets_.size()>=2048) return overflow_;
        return buckets_.emplace(fn,Bucket{pc,std::string(name)}).first->second;
    }
    template<class F> void timed(Bucket &b, std::uint32_t budget, const std::uint32_t &left, F &&execute) {
        using Clock=std::chrono::steady_clock;
        const auto start=Clock::now();
        auto record=[&](bool failed){
            b.host_ns+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count());
            ++b.samples; b.guest_blocks+=budget-left; b.failures+=failed;
        };
        try { execute(); } catch (...) {record(true);throw;}
        record(runtime_->stopped());
    }
    [[nodiscard]] std::uint64_t dispatches() const noexcept{return dispatches_;}
    [[nodiscard]] std::uint64_t links() const noexcept{return links_;}
    [[nodiscard]] unsigned rate() const noexcept{return rate_;}
    [[nodiscard]] std::vector<Bucket> snapshot() const {
        std::vector<Bucket> out;out.reserve(buckets_.size()+1);
        for(const auto &[fn,b]:buckets_)out.push_back(b);
        if(overflow_.samples)out.push_back(overflow_);
        std::sort(out.begin(),out.end(),[](const auto&a,const auto&b){if(a.host_ns!=b.host_ns)return a.host_ns>b.host_ns;return a.first_pc<b.first_pc;});return out;
    }
private:
    inline static thread_local ScheduledDispatchProfile *active_{};
    Runtime *runtime_;
    unsigned rate_;
    std::uint32_t random_{0x96d5f19bu};
    std::uint64_t dispatches_{},links_{};
    std::unordered_map<Runtime::RecompiledFunction,Bucket> buckets_;
    Bucket overflow_{0,"overflow"};
};
}
