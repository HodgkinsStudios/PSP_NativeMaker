#include "psp_nativemaker/firmware.hpp"
#include "psp_nativemaker/rtc.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include <algorithm>
#include <atomic>
#include <bit>
#include <limits>
#include <stdexcept>
namespace psp_nativemaker {
namespace {
constexpr unsigned invalid_id=0x80110103,too_long=0x80110102,bad_channel=0x80110104,bad_ptr=0x800200d3,bad_mode=0x80000107,bad_arg=0x800200d2;
bool pointer(psprecomp::Runtime&r,unsigned p,unsigned n,unsigned align=4){return p&&!(p&0x80000000u)&&!(p&(align-1))&&r.memory().contains(p,n);}
}
bool Firmware::valid_parameter(unsigned id,std::int32_t value){switch(id){case 2:return value==0||value==1||value==6||value==11;case 3:case 5:case 7:case 9:return value==0||value==1;case 4:return value>=0&&value<=2;case 6:return value>=-720&&value<=840;case 8:return value>=0&&value<=11;case 10:return value>=0&&value<=11;default:return false;}}
Firmware::Firmware(std::shared_ptr<VirtualClock> c,FirmwareConfig cfg,std::shared_ptr<Scheduler> scheduler):clock_(std::move(c)),config_(std::move(cfg)),scheduler_(scheduler){
    if(!clock_||config_.nickname.size()>127||config_.nickname.find('\0')!=std::string::npos)throw std::invalid_argument("Invalid firmware config");
    for(unsigned i=0;i<config_.parameters.size();++i)if(!valid_parameter(i+2,config_.parameters[i]))throw std::invalid_argument("Invalid firmware system parameter");
    impose_language_=static_cast<std::uint32_t>(config_.parameters[6]);
    impose_button_=static_cast<std::uint32_t>(config_.parameters[7]);
    suspend_tick_=display_tick_=clock_->now();
}
bool Firmware::suspend_due()const noexcept{return !locks_&&config_.suspend_idle_us&&clock_->now()-suspend_tick_>=config_.suspend_idle_us;}
bool Firmware::display_idle_due()const noexcept{return config_.display_idle_us&&clock_->now()-display_tick_>=config_.display_idle_us;}
std::uint32_t Firmware::tick(std::uint32_t flag){if(flag!=0&&flag!=1&&flag!=6)return bad_mode;if(!flag||flag==1)suspend_tick_=clock_->now();if(!flag||flag==6)display_tick_=clock_->now();return 0;}
std::uint32_t Firmware::cache_barrier(){// Guest cached/uncached aliases already share coherent backing; no data to flush.
    std::atomic_thread_fence(std::memory_order_seq_cst);if(barriers_!=std::numeric_limits<std::uint64_t>::max())++barriers_;return 0;
}
std::optional<std::uint32_t> Firmware::unix_seconds()const noexcept{auto sec=clock_->now()/1000000;if(sec>std::numeric_limits<std::uint32_t>::max()-config_.unix_epoch_seconds)return {};return static_cast<std::uint32_t>(sec+config_.unix_epoch_seconds);}
// User power callbacks occupy 16 slots; 16..31 are privileged. Initial
// status and later changes are delivered through the ordinary callback queue.
std::uint32_t Firmware::register_power_callback(std::int32_t slot,std::uint32_t id){
    if(slot < -1 || slot >= 32)return 0x80000102u;
    if(slot >= 16)return 0x80000023u;
    auto scheduler=scheduler_.lock();
    if(!scheduler || !scheduler->has_callback(id))return 0x80000100u;
    for(auto &cb:power_callbacks_)if(cb&&!scheduler->has_callback(cb))cb=0;
    const bool automatic=slot==-1;
    if(automatic){auto it=std::find(power_callbacks_.begin(),power_callbacks_.end(),0u);if(it==power_callbacks_.end())return 0x80000022u;slot=static_cast<std::int32_t>(it-power_callbacks_.begin());}
    else if(power_callbacks_[slot])return 0x80000020u;
    auto result=scheduler->notify_callback(id,config_.power_status);
    if(result)return result;
    power_callbacks_[slot]=id;
    return automatic?static_cast<std::uint32_t>(slot):0u;
}
std::uint32_t Firmware::unregister_power_callback(std::int32_t slot){
    if(slot<0||slot>=32)return 0x80000102u;
    if(slot>=16)return 0x80000023u;
    auto scheduler=scheduler_.lock();auto &cb=power_callbacks_[slot];
    if(!cb||!scheduler||!scheduler->has_callback(cb)){cb=0;return 0x80000025u;}
    cb=0;return 0u;
}
void Firmware::set_power_status(std::uint32_t status){
    if(status==config_.power_status)return;
    config_.power_status=status;
    if(auto scheduler=scheduler_.lock())for(auto &cb:power_callbacks_){
        if(cb&&!scheduler->has_callback(cb))cb=0;
        if(cb&&scheduler->notify_callback(cb,status))throw std::runtime_error("Power callback notification overflow");
    }
}
void Firmware::install_imports(psprecomp::Runtime&r,const std::shared_ptr<Firmware>&f){
    auto add=[&](auto lib,auto nid,auto fn){r.register_hle(lib,nid,[f,fn](auto &rt,auto &c){c.set_gpr(2,fn(*f,rt,c));});};
    add("scePower",0x04b7766eu,[](auto&s,auto&,auto&c){return s.register_power_callback(std::bit_cast<std::int32_t>(c.gpr[4]),c.gpr[5]);});
    auto unregister=[](auto&s,auto&,auto&c){return s.unregister_power_callback(std::bit_cast<std::int32_t>(c.gpr[4]));};
    add("scePower",0xdfa8baf8u,unregister);add("scePower",0xdb9d28ddu,unregister);
    add("sceUtility",0x34b78343u,[](auto&s,auto&r,auto&c){if(c.gpr[4]!=1)return invalid_id;auto n=std::bit_cast<std::int32_t>(c.gpr[6]);if(n<=0||static_cast<std::size_t>(n)<=s.config_.nickname.size())return too_long;auto p=c.gpr[5];if(!pointer(r,p,n,1))return bad_ptr;for(unsigned i=0;i<s.config_.nickname.size();++i)r.memory().store8(p+i,static_cast<unsigned char>(s.config_.nickname[i]));r.memory().zero(p+static_cast<unsigned>(s.config_.nickname.size()),n-s.config_.nickname.size());return 0u;});
    add("sceUtility",0xa5da2406u,[](auto&s,auto&r,auto&c){auto id=c.gpr[4],p=c.gpr[5];if(id<2||id>10)return invalid_id;if(!pointer(r,p,4))return bad_ptr;r.memory().store32(p,std::bit_cast<unsigned>(s.config_.parameters[id-2]));return 0u;});
    add("sceUtility",0x45c18506u,[](auto&s,auto&,auto&c){auto id=c.gpr[4];auto value=std::bit_cast<std::int32_t>(c.gpr[5]);if(id!=2&&id!=3)return invalid_id;if(!valid_parameter(id,value))return id==2?bad_channel:bad_arg;s.config_.parameters[id-2]=value;return 0u;});
    // The impose OSD has session-local language and confirmation-button mode.
    // Validate both values before changing either; zero output addresses are optional.
    add("sceImpose",0x36aa6e91u,[](auto&s,auto&,auto&c){
        const auto language=c.gpr[4],button=c.gpr[5];
        if(language>11||button>1)return bad_arg;
        s.impose_language_=language;s.impose_button_=button;return 0u;
    });
    add("sceImpose",0x24fd7bcfu,[](auto&s,auto&r,auto&c){
        const auto lang=c.gpr[4],button=c.gpr[5];
        if((lang&&!pointer(r,lang,4))||(button&&!pointer(r,button,4)))return bad_ptr;
        if(lang)r.memory().store32(lang,s.impose_language_);
        if(button)r.memory().store32(button,s.impose_button_);
        return 0u;
    });
    add("sceOpenPSID",0xc69bebceu,[](auto&s,auto&r,auto&c){auto p=c.gpr[4];if(!pointer(r,p,16,1))return bad_ptr;if(!s.config_.open_psid)return 0x80000004u;r.memory().copy_in(p,*s.config_.open_psid);return 0u;});
    // Debug general-purpose output is a void service. Store the output latch
    // per firmware instance; do not mutate a return register for a void call.
    r.register_hle("UtilsForUser",0x6ad345d7u,[f](auto &,auto &c){f->debug_output_bits_=c.gpr[4];});
    add("UtilsForUser",0x37fb5c42u,[](auto&s,auto&,auto&){return static_cast<std::uint32_t>(s.debug_input_switches_);});
    // Explicit configurable time origin + deterministic guest clock. No host wall-clock reads.
    add("UtilsForUser",0x91e4f6a7u,[](auto&s,auto&,auto&){return static_cast<unsigned>(s.clock_->now());});
    add("UtilsForUser",0x27cc57f0u,[](auto&s,auto&r,auto&c){auto p=c.gpr[4];auto sec=s.unix_seconds();if(!sec||(p&&!pointer(r,p,4)))return 0xffffffffu;if(p)r.memory().store32(p,*sec);return *sec;});
    add("UtilsForUser",0x71ec4271u,[](auto&s,auto&r,auto&c){auto tv=c.gpr[4],tz=c.gpr[5];auto sec=s.unix_seconds();if(!sec||(tv&&!pointer(r,tv,8))||(tz&&!pointer(r,tz,8)))return 0xffffffffu;if(tv){r.memory().store32(tv,*sec);r.memory().store32(tv+4,static_cast<unsigned>(s.clock_->now()%1000000));}if(tz){r.memory().store32(tz,std::bit_cast<unsigned>(-s.config_.parameters[4]));r.memory().store32(tz+4,static_cast<unsigned>(s.config_.parameters[5]));}return 0u;});
    add("sceSuspendForUser",0xeadb1bd7u,[](auto&s,auto&,auto&c){if(c.gpr[4])return bad_mode;if(s.locks_==std::numeric_limits<unsigned>::max())return bad_arg;++s.locks_;return 0u;});
    add("sceSuspendForUser",0x3aee7261u,[](auto&s,auto&,auto&c){if(c.gpr[4])return bad_mode;if(!s.locks_)return bad_arg;--s.locks_;return 0u;});
    add("sceSuspendForUser",0x090ccb3fu,[](auto&s,auto&,auto&c){return s.tick(c.gpr[4]);});
    // Volatile RAM is reserved below user partition and stack allocations.
    // Model the nonblocking global lock per guest instance, not per thread.
    // Optional invalid output pointers are ignored, as in the reference API.
    auto try_volatile=[](auto&s,auto&r,auto&c){
        if(c.gpr[4])return bad_mode;
        if(s.volatile_locked_)return 0x802b0200u;
        if(!r.memory().contains(0x08400000u,0x00400000u))return 0x80000004u;
        if(pointer(r,c.gpr[5],4))r.memory().store32(c.gpr[5],0x08400000u);
        if(pointer(r,c.gpr[6],4))r.memory().store32(c.gpr[6],0x00400000u);
        s.volatile_locked_=true;return 0u;
    };
    auto unlock_volatile=[](auto&s,auto&,auto&c){
        if(c.gpr[4])return bad_mode;
        if(!s.volatile_locked_)return 0x800201aeu;
        s.volatile_locked_=false;return 0u;
    };
    add("sceSuspendForUser",0xa14f40b2u,try_volatile);
    add("sceSuspendForUser",0xa569e425u,unlock_volatile);
    add("scePower",0xfa97a599u,try_volatile);
    add("scePower",0xb3edd801u,unlock_volatile);
    // Blocking volatile memory lock remains unregistered until wait semantics are implemented.

    // Coherent memory model: data-cache writeback and invalidate are serialized barriers.
    // No I-cache support is claimed: self-modifying guest code is not recompiled dynamically.
    auto all=[](auto&s,auto&,auto&){return s.cache_barrier();};
    auto range=[](auto&s,auto&r,auto&c){auto p=c.gpr[4],n=c.gpr[5];if(std::bit_cast<std::int32_t>(n)<0||(n&&!pointer(r,p,n,1)))return bad_ptr;return s.cache_barrier();};
    add("UtilsForUser",0x79d1c3fau,all);add("UtilsForUser",0xb435dec5u,all);add("UtilsForUser",0x3ee30821u,range);add("UtilsForUser",0x34b9fa9eu,range);add("UtilsForUser",0xbfa98062u,range);
}
std::shared_ptr<Firmware> install_firmware(psprecomp::Runtime&r,const std::shared_ptr<VirtualClock>&c,FirmwareConfig config,std::shared_ptr<Scheduler> scheduler){auto f=std::make_shared<Firmware>(c,std::move(config),std::move(scheduler));f->install_imports(r,f);install_rtc(r,c,f->config());return f;}
}
