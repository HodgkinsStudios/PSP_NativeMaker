#include "psp_nativemaker/firmware.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_firmware_fixture {void register_generated_functions(Runtime &);}
using namespace psprecomp;using namespace psp_nativemaker;
namespace {
constexpr unsigned root=0x08804000,buf=0x08808000,sp=0x08a20000;
void check(bool b,const char*msg){if(!b)throw std::runtime_error(msg);}
struct F{Runtime r;std::shared_ptr<VirtualClock> c=install_system_clock(r);std::shared_ptr<SyncObjects>sy=install_sync_objects(r);std::shared_ptr<Scheduler>s=install_scheduler(r,c,sy,0x08900000,0x08910000);std::shared_ptr<Firmware> f;
 F(){FirmwareConfig cfg;cfg.nickname="NativeMaker";cfg.open_psid=std::array<std::uint8_t,16>{0x10,0x21,0x32,0x43,0x54,0x65,0x76,0x87,0x98,0xa9,0xba,0xcb,0xdc,0xed,0xfe,0x0f};cfg.parameters[4]=-300;cfg.parameters[5]=1;cfg.parameters[6]=2;cfg.unix_epoch_seconds=1000;cfg.suspend_idle_us=100;cfg.display_idle_us=50;f=install_firmware(r,c,cfg);}
 unsigned call(const char*lib,unsigned nid,unsigned a=0,unsigned b=0,unsigned d=0){AllegrexContext x{};x.set_gpr(4,a);x.set_gpr(5,b);x.set_gpr(6,d);r.invoke_import(lib,nid,x);return x.gpr[2];}
};}
int main(int argc,char **argv){if(argc!=2)return 2;try{
 F f;auto &m=f.r.memory();F other;auto util=[&](auto... a){return f.call("sceUtility",a...);};auto power=[&](auto...a){return f.call("sceSuspendForUser",a...);};auto time=[&](auto...a){return f.call("UtilsForUser",a...);};
 m.store32(buf,0xabcdef01);check(util(0x34b78343,1,buf,5)==0x80110102&&m.load32(buf)==0xabcdef01,"short nickname buffer untouched");check(util(0x34b78343,1,buf,32)==0&&m.read_c_string(buf)=="NativeMaker"&&m.load32(buf+28)==0,"configured nickname and padding");check(util(0x34b78343,2,buf,32)==0x80110103,"invalid string ID");
 check(util(0xa5da2406,6,buf)==0&&m.load32(buf)==static_cast<unsigned>(-300),"timezone signed value");check(util(0xa5da2406,8,buf)==0&&m.load32(buf)==2,"language config");check(util(0x45c18506,2,6)==0&&util(0xa5da2406,2,buf)==0&&m.load32(buf)==6,"mutable adhoc channel");check(other.f->config().parameters[0]==0,"instance isolation");check(util(0x45c18506,2,7)==0x80110104&&util(0x45c18506,8,1)==0x80110103,"reject invalid channel and read-only parameter");check(util(0xa5da2406,8,0)==0x800200d3,"bad output pointer");
 // Session-local impose settings start from preferences but do not modify them.
 auto impose=[&](auto...a){return f.call("sceImpose",a...);};
 check(impose(0x24fd7bcf,buf,buf+4)==0&&m.load32(buf)==2&&m.load32(buf+4)==1,"impose defaults");
 check(impose(0x36aa6e91,11,0)==0&&impose(0x24fd7bcf,buf,buf+4)==0&&m.load32(buf)==11&&m.load32(buf+4)==0,"impose setter/getter");
 check(impose(0x36aa6e91,12,1)==0x800200d2&&impose(0x36aa6e91,0,2)==0x800200d2&&impose(0x36aa6e91,0xffffffffu,1)==0x800200d2,"impose rejects invalid settings");
 check(impose(0x24fd7bcf,buf,buf+4)==0&&m.load32(buf)==11&&m.load32(buf+4)==0,"invalid setter atomicity");
 m.store32(buf,0x12345678);check(impose(0x24fd7bcf,buf,1)==0x800200d3&&m.load32(buf)==0x12345678,"invalid getter pointer atomicity");
 check(impose(0x24fd7bcf,0,buf)==0&&m.load32(buf)==0&&impose(0x24fd7bcf,buf,0)==0&&m.load32(buf)==11&&impose(0x24fd7bcf,0,0)==0,"optional outputs");
 check(util(0xa5da2406,8,buf)==0&&m.load32(buf)==2&&other.call("sceImpose",0x24fd7bcf,buf,buf+4)==0&&other.r.memory().load32(buf)==2&&other.r.memory().load32(buf+4)==1,"impose preference and instance isolation");
 f.c->advance(50);check(f.f->display_idle_due()&&!f.f->suspend_due(),"idle policy display");check(power(0xeadb1bd7,0)==0&&power(0xeadb1bd7,0)==0,"nested power locks");f.c->advance(100);check(!f.f->suspend_due()&&f.f->power_locks()==2,"lock prevents suspend");check(power(0x3aee7261,0)==0&&!f.f->suspend_due()&&power(0x3aee7261,0)==0&&f.f->suspend_due(),"balanced unlock");check(power(0x3aee7261,0)==0x800200d2,"unlock underflow");check(power(0x090ccb3f,6)==0&&!f.f->display_idle_due()&&f.f->suspend_due(),"display-only tick");check(power(0x090ccb3f,0)==0&&!f.f->suspend_due(),"all idle reset");
 // Nonblocking volatile memory lock and error state are shared by aliases, but isolated by Runtime.
 m.store32(buf,0xaabbccdd);m.store32(buf+4,0x11223344);
 check(power(0xa14f40b2,1,buf,buf+4)==0x80000107&&m.load32(buf)==0xaabbccdd,"invalid volatile mode untouched");
 check(power(0xa569e425,0)==0x800201ae,"volatile unlock underflow");
 check(power(0xa14f40b2,0,buf,buf+4)==0&&m.load32(buf)==0x08400000&&m.load32(buf+4)==0x00400000,"volatile lock returns real mapped region");
 m.store32(0x08400000,0x89abcdef);m.store32(0x087ffffc,0x12345678);
 check(m.load32(0x48400000)==0x89abcdef&&m.load32(0x087ffffc)==0x12345678,"whole volatile memory usable");
 m.store32(buf,0xfeedbeef);check(f.call("scePower",0xfa97a599,0,buf,buf+4)==0x802b0200&&m.load32(buf)==0xfeedbeef,"alias contention without output writes");
 check(other.call("sceSuspendForUser",0xa14f40b2,0,buf,buf+4)==0&&other.r.memory().load32(0x08400000)==0,"instance isolation");
 check(power(0xa569e425,2)==0x80000107&&f.call("scePower",0xb3edd801,0)==0,"unlock alias and bad mode");
 check(power(0xa14f40b2,0,0,buf+4)==0&&m.load32(buf+4)==0x00400000&&power(0xa569e425,0)==0,"independent optional outputs");
 check(!f.r.has_hle("sceSuspendForUser",0x3e0271d3),"blocking lock not falsely bound");
 f.c->advance(2000123);check(time(0x91e4f6a7)==2000273&&time(0x27cc57f0,buf)==1002&&m.load32(buf)==1002,"deterministic libc time");check(time(0x71ec4271,buf,buf+8)==0&&m.load32(buf)==1002&&m.load32(buf+4)==273&&m.load32(buf+8)==300&&m.load32(buf+12)==1,"timeval/timezone ABI");m.store32(buf,0xaabbccdd);check(time(0x71ec4271,buf,1)==0xffffffff&&m.load32(buf)==0xaabbccdd,"timeval output atomic on bad timezone pointer");
 m.store32(buf,0x12345678);check(time(0x79d1c3fa)==0&&time(0x3ee30821,buf,4)==0&&m.load32(buf|0x40000000)==0x12345678&&f.f->coherent_barriers()==2,"coherent cached/uncached barrier");check(time(0x3ee30821,0,4)==0x800200d3&&f.f->coherent_barriers()==2,"bad range not counted");check(!f.r.has_hle("UtilsForUser",0x920f104a),"I-cache not falsely implemented");
 {AllegrexContext gpio{};gpio.set_gpr(4,0x89abcdef);gpio.set_gpr(2,0x12345678);f.r.invoke_import("UtilsForUser",0x6ad345d7,gpio);check(f.f->debug_output_bits()==0x89abcdef&&gpio.gpr[2]==0x12345678&&other.f->debug_output_bits()==0,"debug output latch, void ABI, instance isolation");check(time(0x37fb5c42)==0,"retail debug input switches");Runtime dev;auto clock=install_system_clock(dev);auto firmware=install_firmware(dev,clock);firmware->set_debug_input_switches(0x5a);dev.invoke_import("UtilsForUser",0x37fb5c42,gpio);check(gpio.gpr[2]==0x5a&&firmware->debug_output_bits()==0,"explicit developer input switches");}
 check(f.call("sceOpenPSID",0xc69bebce,buf)==0&&m.load32(buf)==0x43322110&&m.load32(buf+12)==0x0ffeeddc,"explicit PSID bytes");check(f.call("sceOpenPSID",0xc69bebce,0)==0x800200d3,"PSID invalid pointer");
 {Runtime noid;auto clock=install_system_clock(noid);auto firmware=install_firmware(noid,clock);AllegrexContext c{};c.gpr[4]=buf;noid.memory().store32(buf,0xabcdef01);noid.invoke_import("sceOpenPSID",0xc69bebce,c);check(c.gpr[2]==0x80000004&&noid.memory().load32(buf)==0xabcdef01,"unconfigured PSID fails without writing");}
 auto elf=Elf32Image::from_file(argv[1]);ModuleLoader loader(f.r);loader.load("firmware",elf,sha256_file(argv[1]),root);module_firmware_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"native firmware link");AllegrexContext x{};x.pc=root;x.set_gpr(4,buf);x.set_gpr(29,sp);x.set_gpr(31,0xfffffff0);auto id=f.s->adopt(x,32);check(f.s->run(20,4)==Scheduler::Result::Complete&&f.s->context(id)->gpr[2]==1002&&m.read_c_string(buf)=="NativeMaker","generated AOT uses real firmware config and time");
 std::cout<<"Firmware config, deterministic time, coherent data-cache barriers, nested power locks and native AOT firmware calls passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
