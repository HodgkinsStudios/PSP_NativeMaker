#include "psp_nativemaker/rtc.hpp"
#include <bit>
#include <chrono>
#include <limits>
#include <stdexcept>
namespace psp_nativemaker {
namespace {
using namespace std::chrono;
using U32=std::uint32_t;using U64=std::uint64_t;using S64=std::int64_t;
constexpr U32 bad_ptr=0x800200d3u,bad_value=0x800001feu,bad_arg=0x800001ffu;
constexpr U64 second_us=1000000,minute_us=60*second_us,day_us=1440*minute_us;
constexpr auto first_day=sys_days{year{1}/1/1};
constexpr U64 unix_tick=U64((sys_days{year{1970}/1/1}-first_day).count())*day_us;
constexpr U64 end_tick=U64((sys_days{year{10000}/1/1}-first_day).count())*day_us;
static_assert(unix_tick==62135596800000000ULL);
struct Date {U32 y,m,d,h,min,s,us;};
bool valid_ptr(const psprecomp::GuestMemory& m,U32 p,U32 n){return p&&!(p&0x80000003u)&&U64(p)+n<=0x100000000ULL&&m.contains(p,n);}
U64 read_tick(const psprecomp::GuestMemory&m,U32 p){return U64(m.load32(p))|(U64(m.load32(p+4))<<32);}
void write_tick(psprecomp::GuestMemory&m,U32 p,U64 t){m.store32(p,U32(t));m.store32(p+4,U32(t>>32));}
Date read_date(const psprecomp::GuestMemory&m,U32 p){return {m.load16(p),m.load16(p+2),m.load16(p+4),m.load16(p+6),m.load16(p+8),m.load16(p+10),m.load32(p+12)};}
void write_date(psprecomp::GuestMemory&m,U32 p,const Date&d){m.store16(p,d.y);m.store16(p+2,d.m);m.store16(p+4,d.d);m.store16(p+6,d.h);m.store16(p+8,d.min);m.store16(p+10,d.s);m.store32(p+12,d.us);}
int validate(Date d){
    if(d.y<1||d.y>9999)return -1;
    if(d.m<1||d.m>12)return -2;
    if(d.d<1||d.d>31||!(year{int(d.y)}/month{d.m}/day{d.d}).ok())return -3;
    if(d.h>23)return -4;
    if(d.min>59)return -5;
    if(d.s>59)return -6;
    if(d.us>=second_us)return -7;
    return 0;
}
U64 to_tick(Date d){return U64((sys_days{year{int(d.y)}/month{d.m}/day{d.d}}-first_day).count())*day_us+U64(d.h)*60*minute_us+d.min*minute_us+d.s*second_us+d.us;}
Date from_tick(U64 t){const year_month_day ymd{first_day+days{S64(t/day_us)}};t%=day_us;return {U32(int(ymd.year())),unsigned(ymd.month()),unsigned(ymd.day()),U32(t/(60*minute_us)),U32(t/minute_us%60),U32(t/second_us%60),U32(t%second_us)};}
// Calendar conversion is bounded; fixed tick arithmetic is modulo 2^64.
std::optional<U64> offset(U64 t,S64 delta){if(t>=end_tick)return {};if(delta<0){const auto magnitude=U64(0)-U64(delta);if(magnitude>t)return {};return t-magnitude;}if(U64(delta)>=end_tick-t)return {};return t+U64(delta);}
std::optional<U64> current(const VirtualClock& c,const FirmwareConfig& f){const auto base=unix_tick+U64(f.unix_epoch_seconds)*second_us;if(c.now()>=end_tick-base)return {};return base+c.now();}
S64 local_minutes(const FirmwareConfig& f){return S64(f.parameters[4])+60*S64(f.parameters[5]);}
U64 wide_arg(const psprecomp::AllegrexContext&c){return U64(c.gpr[6])|(U64(c.gpr[7])<<32);}
}
void install_rtc(psprecomp::Runtime&r,std::shared_ptr<VirtualClock> clock,FirmwareConfig config){
    if(!clock)throw std::invalid_argument("RTC requires guest clock");
    auto add=[&](U32 nid,auto fn){r.register_hle("sceRtc",nid,[fn](auto&r,auto&c){c.set_gpr(2,fn(r.memory(),c));});};
    add(0xc41c2853u,[](auto&,auto&){return U32(second_us);});
    add(0x3f7ad767u,[clock,config](auto&m,auto&c){auto p=c.gpr[4];if(!valid_ptr(m,p,8))return bad_ptr;auto t=current(*clock,config);if(!t)return bad_value;write_tick(m,p,*t);return 0u;});
    auto get_clock=[clock,config](bool local){return [clock,config,local](auto&m,auto&c){auto p=c.gpr[4];if(!valid_ptr(m,p,16))return bad_ptr;auto now=current(*clock,config);if(!now)return bad_value;auto minutes=local?local_minutes(config):S64(std::bit_cast<std::int32_t>(c.gpr[5]));auto t=offset(*now,minutes*S64(minute_us));if(!t)return bad_value;write_date(m,p,from_tick(*t));return 0u;};};
    add(0x4cfa57b0u,get_clock(false));add(0xe7c27d1bu,get_clock(true));
    auto convert=[config](bool to_local){return [config,to_local](auto&m,auto&c){auto src=c.gpr[4],dst=c.gpr[5];if(!valid_ptr(m,src,8)||!valid_ptr(m,dst,8))return bad_ptr;auto t=offset(read_tick(m,src),local_minutes(config)*S64(minute_us)*(to_local?1:-1));if(!t)return bad_value;write_tick(m,dst,*t);return 0u;};};
    add(0x34885e0du,convert(true));add(0x779242a2u,convert(false));
    add(0x42307a17u,[](auto&,auto&c){auto y=c.gpr[4];return y>=1&&y<=9999?U32(year{int(y)}.is_leap()):bad_arg;});
    add(0x05ef322cu,[](auto&,auto&c){auto y=c.gpr[4],m=c.gpr[5];if(y<1||y>9999||m<1||m>12)return bad_arg;return U32(unsigned((year{int(y)}/month{m}/last).day()));});
    add(0x57726bc1u,[](auto&,auto&c){Date d{c.gpr[4],c.gpr[5],c.gpr[6],0,0,0,0};if(validate(d))return bad_arg;return U32(weekday{sys_days{year{int(d.y)}/month{d.m}/day{d.d}}}.c_encoding());});
    add(0x4b1b5e82u,[](auto&m,auto&c){if(!valid_ptr(m,c.gpr[4],16))return bad_ptr;return U32(validate(read_date(m,c.gpr[4])));});
    add(0x7ed29e40u,[](auto&m,auto&c){auto p=c.gpr[4],src=c.gpr[5];if(!valid_ptr(m,p,16)||!valid_ptr(m,src,8))return bad_ptr;auto t=read_tick(m,src);if(t>=end_tick)return bad_value;write_date(m,p,from_tick(t));return 0u;});
    add(0x6ff40accu,[](auto&m,auto&c){auto p=c.gpr[4],dst=c.gpr[5];if(!valid_ptr(m,p,16)||!valid_ptr(m,dst,8))return bad_ptr;auto d=read_date(m,p);if(validate(d))return bad_value;write_tick(m,dst,to_tick(d));return 0u;});
    add(0x9ed0ae87u,[](auto&m,auto&c){auto a=c.gpr[4],b=c.gpr[5];if(!valid_ptr(m,a,8)||!valid_ptr(m,b,8))return bad_ptr;auto x=read_tick(m,a),y=read_tick(m,b);return x<y?0xffffffffu:x>y?1u:0u;});
    auto tick_add=[](U64 scale,bool wide){return [scale,wide](auto&m,auto&c){auto dst=c.gpr[4],src=c.gpr[5];if(!valid_ptr(m,dst,8)||!valid_ptr(m,src,8))return bad_ptr;const U64 n=wide?wide_arg(c):U64(S64(std::bit_cast<std::int32_t>(c.gpr[6])));write_tick(m,dst,read_tick(m,src)+n*scale);return 0u;};};
    add(0x44f45e05u,tick_add(1,true));add(0x26d25a5du,tick_add(1,true));add(0xf2a4afe5u,tick_add(second_us,true));add(0xe6605bcau,tick_add(minute_us,true));add(0x26d7a24au,tick_add(60*minute_us,false));add(0xe51b4b7au,tick_add(day_us,false));add(0xcf3a2ca8u,tick_add(7*day_us,false));
    auto set_unix=[](bool wide){return [wide](auto&m,auto&c){auto p=c.gpr[4];if(!valid_ptr(m,p,16))return bad_ptr;const auto n=wide?std::bit_cast<S64>(wide_arg(c)):S64(c.gpr[5]);if(n<-S64(unix_tick/second_us)||n>=S64((end_tick-unix_tick)/second_us))return bad_value;auto t=offset(unix_tick,n*S64(second_us));if(!t)return bad_value;write_date(m,p,from_tick(*t));return 0u;};};
    auto get_unix=[](bool wide){return [wide](auto&m,auto&c){auto p=c.gpr[4],dst=c.gpr[5];if(!valid_ptr(m,p,16)||!valid_ptr(m,dst,wide?8:4))return bad_ptr;auto d=read_date(m,p);if(validate(d))return bad_value;const auto n=S64(to_tick(d)/second_us)-S64(unix_tick/second_us);if(wide)write_tick(m,dst,U64(n));else{if(n<0||U64(n)>std::numeric_limits<U32>::max())return bad_value;m.store32(dst,U32(n));}return 0u;};};
    add(0x3a807cc8u,set_unix(false));add(0x1909c99bu,set_unix(true));add(0x27c4594cu,get_unix(false));add(0xe1c93e47u,get_unix(true));
}
}
