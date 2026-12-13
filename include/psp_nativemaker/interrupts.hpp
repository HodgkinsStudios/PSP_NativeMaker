#pragma once
#include "psp_nativemaker/scheduler.hpp"
namespace psp_nativemaker {
// Serialized host-thread delivery. The runtime does not model the physical INTC.
class Interrupts : public std::enable_shared_from_this<Interrupts> {
public:
    explicit Interrupts(std::shared_ptr<Scheduler>);
    bool raise(std::uint32_t intr,std::uint32_t sub);
    std::size_t raise_all(std::uint32_t intr);
    void connect_vblank(bool enable=true);
    void install_imports(psprecomp::Runtime &);
private:
    struct Handler {std::uint32_t entry{},gp{},arg{};bool enabled{};std::uint64_t generation{};bool vblank_pending{};};
    std::shared_ptr<Scheduler> scheduler_;
    std::map<std::pair<std::uint32_t,std::uint32_t>,Handler> handlers_;
    std::uint64_t generation_{};
    bool vblank_connected_{};std::uint64_t vblank_event_{},vblank_generation_{};
    void refresh_vblank();
    bool raise_internal(std::uint32_t,std::uint32_t,bool);
};
std::shared_ptr<Interrupts> install_interrupts(psprecomp::Runtime &,std::shared_ptr<Scheduler>,bool vblank=false);
}
