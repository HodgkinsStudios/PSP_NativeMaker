#include "psp_nativemaker/clock.hpp"
#include <limits>
#include <stdexcept>
namespace psp_nativemaker {
namespace {
constexpr std::uint32_t invalid_pointer=0x800200D3u;
bool valid(psprecomp::Runtime &r,std::uint32_t a,std::uint32_t length){return a!=0 && (a&3)==0 && r.memory().contains(a,length);}
void wide(psprecomp::AllegrexContext &c,std::uint64_t v){c.set_gpr(2,static_cast<std::uint32_t>(v));c.set_gpr(3,static_cast<std::uint32_t>(v>>32));}
void store(psprecomp::Runtime &r,std::uint32_t a,std::uint64_t v){r.memory().store32(a,static_cast<std::uint32_t>(v));r.memory().store32(a+4,static_cast<std::uint32_t>(v>>32));}
std::uint64_t load(psprecomp::Runtime &r,std::uint32_t a){return r.memory().load32(a)|(std::uint64_t(r.memory().load32(a+4))<<32);}
}
void VirtualClock::advance(std::uint64_t elapsed){if(elapsed>std::numeric_limits<std::uint64_t>::max()-now_)throw std::overflow_error("Guest clock overflow");now_+=elapsed;}
std::shared_ptr<VirtualClock> install_system_clock(psprecomp::Runtime &rt){
    auto state=std::make_shared<VirtualClock>();
    auto add=[&](auto nid,auto fn){rt.register_hle("ThreadManForUser",nid,fn);};
    add(0x369ED59Du,[state](auto &,auto &c){c.set_gpr(2,static_cast<std::uint32_t>(state->now()));});
    add(0x82BC5777u,[state](auto &,auto &c){wide(c,state->now());});
    add(0xDB738F35u,[state](auto &r,auto &c){if(!valid(r,c.gpr[4],8)){c.set_gpr(2,invalid_pointer);return;}store(r,c.gpr[4],state->now());c.set_gpr(2,0);});
    add(0x110DEC9Au,[](auto &r,auto &c){if(!valid(r,c.gpr[5],8)){c.set_gpr(2,invalid_pointer);return;}store(r,c.gpr[5],c.gpr[4]);c.set_gpr(2,0);});
    add(0xC8CD158Cu,[](auto &,auto &c){wide(c,c.gpr[4]);});
    auto convert=[](auto &r,auto &c,std::uint64_t v,std::uint32_t sec,std::uint32_t usec){
        if((sec && !valid(r,sec,4)) || (usec && !valid(r,usec,4))){c.set_gpr(2,invalid_pointer);return;}
        if(sec)r.memory().store32(sec,static_cast<std::uint32_t>(v/1000000));
        if(usec)r.memory().store32(usec,static_cast<std::uint32_t>(v%1000000));
        c.set_gpr(2,0);
    };
    add(0xBA6B92E2u,[convert](auto &r,auto &c){if(!valid(r,c.gpr[4],8)){c.set_gpr(2,invalid_pointer);return;}convert(r,c,load(r,c.gpr[4]),c.gpr[5],c.gpr[6]);});
    add(0xE1619D7Cu,[convert](auto &r,auto &c){convert(r,c,c.gpr[4]|(std::uint64_t(c.gpr[5])<<32),c.gpr[6],c.gpr[7]);});
    return state;
}
}
