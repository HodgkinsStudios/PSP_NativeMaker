#include "psp_nativemaker/controller.hpp"
#include <algorithm>
#include <charconv>
#include <sstream>
#include <string>
#include <limits>
#include <stdexcept>
namespace psp_nativemaker {
namespace {
constexpr std::uint32_t invalid_pointer=0x80000103,invalid_size=0x80000104,invalid_mode=0x80000107,invalid_value=0x800001fe,cannot_wait=0x800201a7;

constexpr auto max64=std::numeric_limits<std::uint64_t>::max();
std::uint64_t saturating_add(std::uint64_t a,std::uint64_t b){return b>max64-a?max64:a+b;}
bool valid(psprecomp::GuestMemory &m,std::uint32_t p,std::size_t bytes){return p&&!(p&3)&&m.contains(p,bytes);}
}
namespace {
std::uint64_t replay_number(std::string_view token,bool hex=false){
    int base=10;if(hex&&token.starts_with("0x")){token.remove_prefix(2);base=16;}
    std::uint64_t v{};auto res=std::from_chars(token.data(),token.data()+token.size(),v,base);
    if(token.empty()||res.ec!=std::errc{}||res.ptr!=token.data()+token.size())throw std::invalid_argument("Invalid controller replay number");return v;
}
void validate_replay(std::span<const ControllerReplayEvent> events,std::uint64_t earliest){
    if(events.size()>4096)throw std::invalid_argument("Too many controller replay events");
    std::optional<std::uint64_t> previous;
    for(const auto &e:events){if(e.guest_us<earliest||(previous&&e.guest_us<=*previous)||(e.input.buttons&~controller_user_buttons))throw std::invalid_argument("Invalid controller replay event");previous=e.guest_us;}
}
}
std::vector<ControllerReplayEvent> parse_controller_replay(std::istream &in){
    std::vector<ControllerReplayEvent> events;std::array<char,513> buf{};
    while(in.getline(buf.data(),buf.size())){
        std::string line(buf.data());if(line.size()!=static_cast<std::size_t>(in.gcount())-(in.eof()?0:1))throw std::invalid_argument("NUL in controller replay");
        if(auto pos=line.find('#');pos!=std::string::npos)line.resize(pos);
        std::istringstream row(line);std::string a,b,c,d,extra;if(!(row>>a))continue;
        if(!(row>>b>>c>>d)||(row>>extra))throw std::invalid_argument("Controller replay requires four fields");
        auto when=replay_number(a),buttons=replay_number(b,true),x=replay_number(c),y=replay_number(d);
        if(buttons>0xffffffffu||x>255||y>255||events.size()==4096)throw std::invalid_argument("Controller replay field out of range");
        events.push_back({when,{static_cast<std::uint32_t>(buttons),static_cast<std::uint8_t>(x),static_cast<std::uint8_t>(y)}});
    }
    if(in.bad()||!in.eof())throw std::invalid_argument("Unreadable or oversized controller replay line");
    validate_replay(events,0);return events;
}
std::shared_ptr<ControllerReplayStatus> schedule_controller_replay(const std::shared_ptr<Controller>&ctrl,const std::shared_ptr<Scheduler>&s,std::span<const ControllerReplayEvent> events){
    if(!ctrl||!s)throw std::invalid_argument("Controller replay requires controller and scheduler");validate_replay(events,s->guest_time());
    auto status=std::make_shared<ControllerReplayStatus>();status->requested=events.size();std::weak_ptr<Controller> weak=ctrl;
    for(auto e:events)s->schedule_event(e.guest_us,[weak,status,e](Scheduler &scheduler){if(auto c=weak.lock()){c->set_input(e.input);++status->applied;status->last_requested_us=e.guest_us;status->last_applied_us=scheduler.guest_time();}},8,true);
    return status;
}
Controller::Controller(psprecomp::Runtime &r,std::shared_ptr<VirtualClock> c,std::shared_ptr<Scheduler> s):rt_(r),clock_(std::move(c)),scheduler_(s){if(!clock_||!s)throw std::invalid_argument("Controller needs guest clock and scheduler");last_vblank_=LcdTiming::vcount(clock_->now());}
void Controller::set_input(ControllerInput input){sync();input.buttons&=controller_user_buttons;input_=input;}
void Controller::sync(){
    auto now=clock_->now();std::uint64_t count=0,first=0;
    if(cycle_){if(next_periodic_==max64||now<next_periodic_)return;first=next_periodic_;count=1+(now-first)/cycle_;next_periodic_=saturating_add(first,(count-1)*cycle_);next_periodic_=saturating_add(next_periodic_,cycle_);}
    else {auto frame=LcdTiming::vcount(now);if(frame<=last_vblank_)return;first=last_vblank_+1;count=frame-last_vblank_;last_vblank_=frame;}
    // No input changes between samples in this lazy batch. Summarize latch
    // transitions once and keep only the newest 64 samples, even for a long jump.
    make_|=input_.buttons&~previous_buttons_;break_|=previous_buttons_&~input_.buttons;press_|=input_.buttons;release_|=~input_.buttons;previous_buttons_=input_.buttons;
    latch_count_=static_cast<std::uint32_t>(std::min<std::uint64_t>(0x7fffffffu,saturating_add(latch_count_,count)));
    auto retain=std::min<std::uint64_t>(64,count);for(auto i=count-retain;i<count;++i){auto t=cycle_?first+i*cycle_:LcdTiming::start(first+i);history_[write_]={static_cast<std::uint32_t>(t),input_.buttons,mode_?input_.x:std::uint8_t(128),mode_?input_.y:std::uint8_t(128)};write_=(write_+1)%64;}
    unread_=static_cast<unsigned>(std::min<std::uint64_t>(64,saturating_add(unread_,count)));
}
std::uint64_t Controller::next_sample() const {return cycle_?next_periodic_:LcdTiming::start(last_vblank_+1);}
void Controller::arm(){
    auto s=scheduler_.lock();if(!s)return;
    auto at=next_sample();if(at==max64)return;
    if(event_token_&&event_at_==at)return;
    if(event_token_)s->cancel_event(event_token_);
    event_at_=at;auto weak=weak_from_this();event_token_=s->schedule_event(at,[weak](Scheduler &){if(auto c=weak.lock()){c->event_token_=0;c->sync();}});
}
std::uint32_t Controller::set_cycle(std::uint32_t cycle){
    if((cycle&&cycle<5555)||cycle>20000)return invalid_value;
    sync();auto old=cycle_;cycle_=cycle;last_vblank_=LcdTiming::vcount(clock_->now());next_periodic_=saturating_add(clock_->now(),cycle_);
    if(event_token_){if(auto s=scheduler_.lock())s->cancel_event(event_token_);event_token_=0;arm();}return old;
}
std::uint32_t Controller::set_mode(std::uint32_t mode){if(mode>1)return invalid_mode;sync();auto old=mode_;mode_=mode;return old;}
std::optional<std::uint32_t> Controller::copy_samples(std::uint32_t address,std::uint32_t count,bool negative,bool peek){
    sync();auto n=peek?count:std::min<std::uint32_t>(count,unread_);if(!n)return {};
    auto &m=rt_.memory();auto index=(write_+64-n)%64;for(unsigned i=0;i<n;++i){const auto &sample=history_[index];auto p=address+i*16;m.store32(p,sample.timestamp);m.store32(p+4,negative?~sample.buttons:sample.buttons);m.store8(p+8,sample.x);m.store8(p+9,sample.y);m.zero(p+10,6);index=(index+1)%64;}
    if(!peek)unread_=0;
    return n;
}
std::uint32_t Controller::read_samples(std::uint32_t address,std::uint32_t count,bool negative,bool peek){
    if(count>64)return invalid_size;
    if(!count)return 0;
    if(!valid(rt_.memory(),address,count*16u))return invalid_pointer;
    if(peek)return copy_samples(address,count,negative,true).value_or(0);
    auto s=scheduler_.lock();if(!s)return cannot_wait;
    auto weak=weak_from_this();return s->wait_external(0,[weak,address,count,negative]()->std::optional<std::uint32_t>{auto c=weak.lock();if(!c)return cannot_wait;if(auto n=c->copy_samples(address,count,negative,false))return n;if(c->next_sample()==max64)return invalid_value;c->arm();return {};},false);
}
std::uint32_t Controller::latch(std::uint32_t address,bool clear){
    if(!valid(rt_.memory(),address,16))return invalid_pointer;
    sync();auto &m=rt_.memory();m.store32(address,make_);m.store32(address+4,break_);m.store32(address+8,press_);m.store32(address+12,release_);auto n=latch_count_;
    if(clear){make_=break_=press_=release_=latch_count_=0;}return n;
}
void Controller::install_imports(const std::shared_ptr<Controller> &s){
    auto add=[&](auto nid,auto fn){rt_.register_hle("sceCtrl",nid,fn);};
    add(0x6A2774F3u,[s](auto &,auto &c){c.set_gpr(2,s->set_cycle(c.gpr[4]));});
    add(0x1F4011E6u,[s](auto &,auto &c){c.set_gpr(2,s->set_mode(c.gpr[4]));});
    add(0x02BAAD91u,[s](auto &r,auto &c){if(!valid(r.memory(),c.gpr[4],4)){c.set_gpr(2,invalid_pointer);return;}r.memory().store32(c.gpr[4],s->cycle_);c.set_gpr(2,0);});
    add(0xDA6B76A1u,[s](auto &r,auto &c){if(!valid(r.memory(),c.gpr[4],4)){c.set_gpr(2,invalid_pointer);return;}r.memory().store32(c.gpr[4],s->mode_);c.set_gpr(2,0);});
    add(0x3A622550u,[s](auto &,auto &c){c.set_gpr(2,s->read_samples(c.gpr[4],c.gpr[5],false,true));});
    add(0xC152080Au,[s](auto &,auto &c){c.set_gpr(2,s->read_samples(c.gpr[4],c.gpr[5],true,true));});
    add(0x1F803938u,[s](auto &,auto &c){c.set_gpr(2,s->read_samples(c.gpr[4],c.gpr[5],false,false));});
    add(0x60B81F86u,[s](auto &,auto &c){c.set_gpr(2,s->read_samples(c.gpr[4],c.gpr[5],true,false));});
    add(0xB1D0E5CDu,[s](auto &,auto &c){c.set_gpr(2,s->latch(c.gpr[4],false));});
    add(0x0B588501u,[s](auto &,auto &c){c.set_gpr(2,s->latch(c.gpr[4],true));});
}
std::shared_ptr<Controller> install_controller(psprecomp::Runtime &r,const std::shared_ptr<VirtualClock> &c,const std::shared_ptr<Scheduler> &s){auto ctrl=std::make_shared<Controller>(r,c,s);ctrl->install_imports(ctrl);return ctrl;}
}
