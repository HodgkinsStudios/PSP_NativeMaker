#include "psp_nativemaker/firmware.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
#include <array>
using namespace psp_nativemaker;using namespace psprecomp;
namespace psprecomp::module_rtc_fixture{void register_generated_functions(Runtime&);}
namespace {
constexpr unsigned p=0x08808000,t=p+32,u=p+48,root=0x08804000,sp=0x08a20000;
constexpr std::uint64_t epoch=62135596800000000ULL;
void check(bool x,const char*m){if(!x)throw std::runtime_error(m);}
struct F{Runtime r;std::shared_ptr<VirtualClock> c=install_system_clock(r);std::shared_ptr<SyncObjects> sy=install_sync_objects(r);std::shared_ptr<Scheduler> s=install_scheduler(r,c,sy,0x08900000,0x08910000);
 F(unsigned seconds=0){FirmwareConfig cfg;cfg.unix_epoch_seconds=seconds;cfg.parameters[4]=-300;cfg.parameters[5]=1;install_firmware(r,c,cfg);}
 unsigned call(unsigned n,unsigned a=0,unsigned b=0,unsigned d=0,unsigned e=0){AllegrexContext x{};x.gpr[4]=a;x.gpr[5]=b;x.gpr[6]=d;x.gpr[7]=e;r.invoke_import("sceRtc",n,x);return x.gpr[2];}
 void tick(unsigned a,std::uint64_t v){r.memory().store32(a,v);r.memory().store32(a+4,v>>32);}
 std::uint64_t tick(unsigned a){return std::uint64_t(r.memory().load32(a))|(std::uint64_t(r.memory().load32(a+4))<<32);}
 void date(std::array<unsigned,7> v){for(unsigned i=0;i<6;++i)r.memory().store16(p+2*i,v[i]);r.memory().store32(p+12,v[6]);}
 bool date_is(std::array<unsigned,7> v){for(unsigned i=0;i<6;++i)if(r.memory().load16(p+2*i)!=v[i])return false;return r.memory().load32(p+12)==v[6];}
};}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 F f;auto&m=f.r.memory();F other(123);check(f.call(0xc41c2853)==1000000,"resolution");check(f.call(0x3f7ad767,t)==0&&f.tick(t)==epoch,"initial UTC");f.c->advance(86400123456ULL);check(f.call(0x3f7ad767,t)==0&&f.tick(t)==epoch+86400123456ULL,"deterministic elapsed tick");check(other.call(0x3f7ad767,t)==0&&other.tick(t)==epoch+123000000,"session independence");
 m.store32(p+16,0xdeadbeef);check(f.call(0x4cfa57b0,p,0)==0&&f.date_is({1970,1,2,0,0,0,123456})&&m.load32(p+16)==0xdeadbeef,"UTC calendar layout");check(f.call(0xe7c27d1b,p)==0&&f.date_is({1970,1,1,20,0,0,123456}),"local fixed timezone+daylight");check(f.call(0x4cfa57b0,p,90)==0&&f.date_is({1970,1,2,1,30,0,123456}),"explicit offset");check(f.call(0x34885e0d,t,u)==0&&f.tick(u)==f.tick(t)-14400000000ULL&&f.call(0x779242a2,u,u)==0&&f.tick(u)==f.tick(t),"local UTC roundtrip in-place");
 check(f.call(0x42307a17,2000)==1&&f.call(0x42307a17,1900)==0&&f.call(0x42307a17,2100)==0,"Gregorian leap years");check(f.call(0x05ef322c,2024,2)==29&&f.call(0x05ef322c,2023,2)==28&&f.call(0x05ef322c,2024,13)==0x800001ff,"month length");check(f.call(0x57726bc1,1970,1,1)==4&&f.call(0x57726bc1,2024,2,29)==4&&f.call(0x57726bc1,1900,2,29)==0x800001ff,"weekday and invalid date");
 f.date({2000,2,29,12,34,56,789123});check(f.call(0x4b1b5e82,p)==0&&f.call(0x6ff40acc,p,t)==0,"valid leap date");check(f.tick(t)==63087424496789123ULL,"independent tick vector");check(f.call(0x7ed29e40,p,t)==0&&f.date_is({2000,2,29,12,34,56,789123}),"date/tick roundtrip");
 for(unsigned i=0;i<7;++i){std::array<unsigned,7> d{2000,2,29,12,34,56,789123};d[i]=std::array<unsigned,7>{0,13,30,24,60,60,1000000}[i];f.date(d);f.tick(u,42);check(f.call(0x4b1b5e82,p)==unsigned(-int(i+1))&&f.call(0x6ff40acc,p,u)==0x800001fe&&f.tick(u)==42,"field errors no writeback");}
 f.tick(t,0);check(f.call(0x7ed29e40,p,t)==0&&f.date_is({1,1,1,0,0,0,0}),"first day");f.tick(t,315537897599999999ULL);check(f.call(0x7ed29e40,p,t)==0&&f.date_is({9999,12,31,23,59,59,999999}),"last supported microsecond");f.tick(t,315537897600000000ULL);check(f.call(0x7ed29e40,p,t)==0x800001fe&&f.date_is({9999,12,31,23,59,59,999999}),"out of range no mutation");
 f.tick(t,100);check(f.call(0x44f45e05,u,t,0xffffffff,0xffffffff)==0&&f.tick(u)==99,"signed tick subtraction");check(f.call(0x26d25a5d,u,t,7,1)==0&&f.tick(u)==4294967403ULL,"wide microseconds argument");for(auto [nid,scale]:std::array<std::pair<unsigned,std::uint64_t>,5>{{{0xf2a4afe5,1000000},{0xe6605bca,60000000},{0x26d7a24a,3600000000ULL},{0xe51b4b7a,86400000000ULL},{0xcf3a2ca8,604800000000ULL}}}){check(f.call(nid,u,t,2)==0&&f.tick(u)==100+2*scale,"fixed interval scaling");}
 check(f.call(0x9ed0ae87,t,u)==0xffffffff&&f.call(0x9ed0ae87,u,t)==1&&f.call(0x9ed0ae87,u,u)==0,"comparison");f.tick(t,0xffffffffffffffffULL);check(f.call(0x44f45e05,t,t,1)==0&&f.tick(t)==0,"defined wrap");
 check(f.call(0x3a807cc8,p,0xffffffff)==0&&f.date_is({2106,2,7,6,28,15,0})&&f.call(0x27c4594c,p,u)==0&&m.load32(u)==0xffffffff,"32-bit Unix roundtrip");check(f.call(0x1909c99b,p,0,0xffffffff,0xffffffff)==0&&f.date_is({1969,12,31,23,59,59,0})&&f.call(0xe1c93e47,p,t)==0&&f.tick(t)==0xffffffffffffffffULL,"signed 64-bit Unix");check(f.call(0x27c4594c,p,u)==0x800001fe,"negative unsigned time rejection");check(f.call(0x1909c99b,p,0,0,0x80000000)==0x800001fe,"wide overflow");
 f.tick(t,42);check(f.call(0x6ff40acc,0,t)==0x800200d3&&f.tick(t)==42&&f.call(0x3f7ad767,0x09fffffc)==0x800200d3,"bounded invalid pointers");
 // Recompile and execute a real PRX call, not only direct HLE dispatch.
 auto image=Elf32Image::from_file(argv[1]);ModuleLoader loader(f.r);loader.load("rtc",image,sha256_file(argv[1]),root);module_rtc_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"native RTC import link");f.date({1970,1,1,0,0,0,1});AllegrexContext x{};x.pc=root;x.gpr[4]=p;x.gpr[5]=t;x.gpr[29]=sp;x.gpr[31]=0xfffffff0;auto id=f.s->adopt(x,32);check(f.s->run(20)==Scheduler::Result::Complete&&f.s->context(id)->gpr[2]==0&&f.tick(t)==epoch+1,"native RTC GetTick");
 std::cout<<"24 RTC imports: deterministic clocks, Gregorian limits, time zone, wide arithmetic, Unix conversions and native PRX call passed\n";return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
