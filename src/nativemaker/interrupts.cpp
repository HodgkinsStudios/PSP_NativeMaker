#include "psp_nativemaker/interrupts.hpp"
#include "psp_nativemaker/display.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>
namespace psp_nativemaker {
namespace { constexpr std::uint32_t bad_intr=0x80020065u,duplicate=0x80020067u,missing=0x80020068u,bad_arg=0x800200d2u; bool valid(unsigned i,unsigned s){return i<67&&s<32;} }
Interrupts::Interrupts(std::shared_ptr<Scheduler>s):scheduler_(std::move(s)){if(!scheduler_)throw std::invalid_argument("Interrupt scheduler required");}
bool Interrupts::raise(std::uint32_t intr,std::uint32_t sub){return raise_internal(intr,sub,false);}
bool Interrupts::raise_internal(std::uint32_t intr,std::uint32_t sub,bool periodic){
    auto key=std::make_pair(intr,sub);auto i=handlers_.find(key);if(i==handlers_.end()||!i->second.enabled||!i->second.entry)return false;
    if(periodic&&i->second.vblank_pending)return true;
    auto generation=i->second.generation,source_generation=vblank_generation_;auto weak=weak_from_this();
    bool queued=scheduler_->queue_interrupt([weak,key,generation,periodic,source_generation]()->std::optional<Scheduler::InterruptCall>{auto self=weak.lock();if(!self)return {};auto i=self->handlers_.find(key);if(i==self->handlers_.end()||!i->second.enabled||i->second.generation!=generation)return {};auto &h=i->second;if(periodic){if(source_generation!=self->vblank_generation_)return {};h.vblank_pending=false;if(!self->vblank_connected_)return {};}return Scheduler::InterruptCall{h.entry,h.gp,key.second,h.arg,0};});
    if(periodic&&queued)i->second.vblank_pending=true;
    return queued;
}
void Interrupts::connect_vblank(bool enable){if(enable!=vblank_connected_){vblank_connected_=enable;++vblank_generation_;for(auto &[key,h]:handlers_)if(key.first==30)h.vblank_pending=false;}refresh_vblank();}
void Interrupts::refresh_vblank(){
    auto active=vblank_connected_&&std::any_of(handlers_.begin(),handlers_.end(),[](const auto &h){return h.first.first==30&&h.second.enabled&&h.second.entry;});
    if(!active){if(vblank_event_)scheduler_->cancel_event(vblank_event_);vblank_event_=0;return;}
    if(vblank_event_)return;
    auto at=LcdTiming::start(LcdTiming::vcount(scheduler_->guest_time())+1);
    if(at==std::numeric_limits<std::uint64_t>::max())return;
    auto weak=weak_from_this();vblank_event_=scheduler_->schedule_event(at,[weak](Scheduler &){if(auto self=weak.lock()){
        self->vblank_event_=0;if(!self->vblank_connected_)return;
        for(const auto &[key,h]:self->handlers_)if(key.first==30&&h.enabled&&h.entry&&!self->raise_internal(key.first,key.second,true))throw std::runtime_error("VBlank interrupt queue overflow");
        self->refresh_vblank();
    }},16,true);
}
std::size_t Interrupts::raise_all(std::uint32_t intr){std::size_t n=0;for(const auto &[key,h]:handlers_)if(key.first==intr&&raise(key.first,key.second))++n;return n;}
void Interrupts::install_imports(psprecomp::Runtime&r){auto self=shared_from_this();auto add=[&](const char*lib,unsigned nid,auto fn){r.register_hle(lib,nid,[self,fn](auto &rt,auto &c){fn(*self,rt,c);});};
    add("Kernel_Library",0x092968F4u,[](auto&s,auto&,auto&c){c.set_gpr(2,s.scheduler_->suspend_interrupts());});
    auto resume=[](auto&s,auto&,auto&c){s.scheduler_->resume_interrupts(c.gpr[4]);};
    add("Kernel_Library",0x5F10D406u,resume);add("Kernel_Library",0x3B84732Du,resume);
    add("Kernel_Library",0xB55249D2u,[](auto&s,auto&,auto&c){c.set_gpr(2,s.scheduler_->interrupts_enabled()?1:0);});
    add("Kernel_Library",0x47A0B729u,[](auto&,auto&,auto&c){c.set_gpr(2,(c.gpr[4]&1)?0:1);});
    add("InterruptManager",0xCA04A2B9u,[](auto&s,auto&r,auto&c){auto i=c.gpr[4],j=c.gpr[5],entry=c.gpr[6];if(!valid(i,j)){c.set_gpr(2,bad_intr);return;}if(!entry||!r.has_function(entry)){c.set_gpr(2,bad_arg);return;}auto key=std::make_pair(i,j);auto it=s.handlers_.find(key);if(it!=s.handlers_.end()&&it->second.entry){c.set_gpr(2,duplicate);return;}bool enabled=it!=s.handlers_.end()&&it->second.enabled;s.handlers_[key]=Handler{entry,c.gpr[28],c.gpr[7],enabled,++s.generation_};s.refresh_vblank();c.set_gpr(2,0);});
    add("InterruptManager",0xD61E6961u,[](auto&s,auto&,auto&c){auto i=c.gpr[4],j=c.gpr[5];if(!valid(i,j)){c.set_gpr(2,bad_intr);return;}c.set_gpr(2,s.handlers_.erase({i,j})?0:missing);s.refresh_vblank();});
    auto enable=[](bool v){return [v](auto&s,auto&,auto&c){auto i=c.gpr[4],j=c.gpr[5];if(!valid(i,j)){c.set_gpr(2,bad_intr);return;}auto &h=s.handlers_[{i,j}];h.enabled=v;h.generation=++s.generation_;h.vblank_pending=false;s.refresh_vblank();c.set_gpr(2,0);};};
    add("InterruptManager",0xFB8E22ECu,enable(true));add("InterruptManager",0x8A389411u,enable(false));
}
std::shared_ptr<Interrupts> install_interrupts(psprecomp::Runtime&r,std::shared_ptr<Scheduler>s,bool vblank){auto i=std::make_shared<Interrupts>(std::move(s));i->install_imports(r);i->connect_vblank(vblank);return i;}
}
