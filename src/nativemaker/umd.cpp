#include "psp_nativemaker/umd.hpp"
#include <limits>
#include <stdexcept>
namespace psp_nativemaker {
namespace {
constexpr std::uint32_t invalid=0x80010016, no_medium=0x80010013, cannot_wait=0x800201a7, timed_out=0x800201a8, cancelled=0x800201a9;
bool disc_name(const psprecomp::GuestMemory &m,std::uint32_t p){
    constexpr char name[]="disc0:"; if(!p||p&0x80000000u||!m.contains(p,sizeof(name)))return false;
    for(unsigned i=0;i<sizeof(name);++i){if(m.load8(p+i)!=static_cast<unsigned char>(name[i]))return false;}return true;
}
}
Umd::Umd(std::shared_ptr<VirtualClock> c,std::shared_ptr<Scheduler> s,Access a):clock_(std::move(c)),scheduler_(s),access_(std::move(a)){if(!clock_||!s)throw std::invalid_argument("UMD requires clock and scheduler");if(access_)access_(false);}
std::uint32_t Umd::state()const noexcept{return present_?(Present|Ready|(active_?Readable:0u)):Absent;}
void Umd::publish(bool changed){if(access_)access_(present_&&active_);if(auto s=scheduler_.lock();s&&callback_){if(!s->has_callback(callback_))callback_=0;else if(s->notify_callback(callback_,state()|(changed?Changed:0u)))throw std::runtime_error("UMD callback notification overflow");}}
void Umd::set_medium(bool inserted,std::uint32_t type){if(inserted&&(!type||(type&~0x70u)))throw std::invalid_argument("Invalid UMD medium type");if(present_==inserted&&(!inserted||type_==type))return;if(present_&&inserted&&access_)access_(false);present_=inserted;active_=inserted;type_=inserted?type:0;error_=0;publish(true);}
std::uint32_t Umd::activate(bool on){if(!present_&&on){error_=no_medium;return no_medium;}if(active_!=on){active_=on;publish(false);}error_=0;return 0;}
std::uint32_t Umd::wait(std::uint32_t mask,std::optional<std::uint32_t> timeout,bool cb){
    constexpr unsigned valid=Absent|Present|NotReady|Ready|Readable;if(!(mask&valid))return invalid;
    auto s=scheduler_.lock();if(!s)return cannot_wait;const auto now=clock_->now();auto epoch=cancel_epoch_;
    std::optional<std::uint64_t> deadline;if(timeout&&*timeout){if(now>std::numeric_limits<std::uint64_t>::max()-*timeout)return invalid;deadline=now+*timeout;}
    auto self=shared_from_this();
    return s->wait_external(0x554d44,[self,mask,epoch,deadline]()->std::optional<std::uint32_t>{if(self->cancel_epoch_!=epoch)return cancelled;if(self->state()&mask)return 0;if(deadline&&self->clock_->now()>=*deadline)return timed_out;return {};},cb,deadline);
}
void Umd::install_imports(psprecomp::Runtime&r,const std::shared_ptr<Umd>&u){
    auto add=[&](auto nid,auto fn){r.register_hle("sceUmdUser",nid,[u,fn](auto &rt,auto &c){c.set_gpr(2,fn(*u,rt,c));});};
    add(0x46ebb729u,[](auto &d,auto&,auto&){return d.present_?1u:0u;});
    add(0x6b4a146cu,[](auto &d,auto&,auto&){return d.state();});
    add(0xc6183d47u,[](auto &d,auto &r,auto &c){return (c.gpr[4]==1||c.gpr[4]==2)&&disc_name(r.memory(),c.gpr[5])?d.activate(true):invalid;});
    add(0xe83742bau,[](auto &d,auto &r,auto &c){return c.gpr[4]==1&&disc_name(r.memory(),c.gpr[5])?d.activate(false):invalid;});
    add(0x8ef08fceu,[](auto &d,auto&,auto &c){return d.wait(c.gpr[4],{},false);});
    add(0x56202973u,[](auto &d,auto&,auto &c){return d.wait(c.gpr[4],c.gpr[5],false);});
    add(0x4a9e5e29u,[](auto &d,auto&,auto &c){return d.wait(c.gpr[4],c.gpr[5],true);});
    add(0x6af9b50au,[](auto &d,auto&,auto&){++d.cancel_epoch_;return 0u;});
    add(0x20628e6fu,[](auto &d,auto&,auto&){return d.error_;});
    add(0x340b7686u,[](auto &d,auto &r,auto &c){auto p=c.gpr[4];if(!p||(p&0x80000003u)||!r.memory().contains(p,8)||r.memory().load32(p)!=8)return invalid;if(!d.present_)return no_medium;r.memory().store32(p+4,d.type_);return 0u;});
    add(0xaee7404du,[](auto &d,auto&,auto &c){auto s=d.scheduler_.lock();if(!s||!s->has_callback(c.gpr[4]))return invalid;d.callback_=c.gpr[4];return 0u;});
    add(0xbd2bde07u,[](auto &d,auto&,auto &c){if(!d.callback_||d.callback_!=c.gpr[4])return invalid;d.callback_=0;return 0u;});
}
std::shared_ptr<Umd> install_umd(psprecomp::Runtime&r,const std::shared_ptr<VirtualClock>&c,const std::shared_ptr<Scheduler>&s,Umd::Access a){auto u=std::make_shared<Umd>(c,s,std::move(a));u->install_imports(r,u);return u;}
}
