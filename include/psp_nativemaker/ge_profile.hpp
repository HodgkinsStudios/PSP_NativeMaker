#pragma once
#include "psp_nativemaker/ge.hpp"
#include <array>
#include <chrono>
namespace psp_nativemaker {
// Optional serialized host-time instrumentation. No changes to guest timing,
// memory or backend calls. Counters include failed calls and their duration.
struct GeProfileBucket {std::uint64_t calls{},vertices{},host_ns{},failures{};};
struct GeProfileSnapshot {
    // Primitive 0..7, then a final bucket for other/invalid primitive values.
    std::array<GeProfileBucket,9> regular{},immediate{};
    GeProfileBucket batch_flush{};
};
class ProfiledGe final:public GeBackend {
public:
    explicit ProfiledGe(std::shared_ptr<GeBackend> backend);
    void draw(psprecomp::GuestMemory&,GeRegisters&,unsigned,unsigned) override;
    void draw_immediate(psprecomp::GuestMemory&,const GeRegisters&,unsigned,std::uint32_t,std::span<const GeImmediateVertex>) override;
    bool wants_batching()const noexcept override{return backend_->wants_batching();}
    bool defer_validated_ram_clut()noexcept override{return backend_->defer_validated_ram_clut();}
    void begin_batch()override{backend_->begin_batch();}
    void flush_batch()override;
    void flush_batch(GeFlushReason)override;
    void end_batch(GeFlushReason)override;
    void end_batch()override;
    [[nodiscard]] GeProfileSnapshot snapshot()const noexcept{return stats_;}
private:
    std::shared_ptr<GeBackend> backend_;
    GeProfileSnapshot stats_{};
    template<class Fn> static void measure(GeProfileBucket&,std::uint64_t,Fn&&);
};
}
