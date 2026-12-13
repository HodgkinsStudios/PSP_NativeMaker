#pragma once
#include "psp_nativemaker/scheduler.hpp"
#include <functional>
namespace psp_nativemaker {
// Explicit host media state, no implied or fabricated mounted game.
class Umd : public std::enable_shared_from_this<Umd> {
public:
    enum State : std::uint32_t {Absent=1,Present=2,Changed=4,NotReady=8,Ready=16,Readable=32};
    using Access = std::function<void(bool)>;
    Umd(std::shared_ptr<VirtualClock>,std::shared_ptr<Scheduler>,Access);
    void set_medium(bool inserted, std::uint32_t type=0x10);
    std::uint32_t state() const noexcept;
    void install_imports(psprecomp::Runtime&,const std::shared_ptr<Umd>&);
private:
    std::shared_ptr<VirtualClock> clock_; std::weak_ptr<Scheduler> scheduler_; Access access_;
    bool present_{},active_{}; std::uint32_t type_{},callback_{},error_{}; std::uint64_t cancel_epoch_{};
    void publish(bool changed);
    std::uint32_t activate(bool);
    std::uint32_t wait(std::uint32_t,std::optional<std::uint32_t>,bool);
};
std::shared_ptr<Umd> install_umd(psprecomp::Runtime&,const std::shared_ptr<VirtualClock>&,const std::shared_ptr<Scheduler>&,Umd::Access access={});
}
