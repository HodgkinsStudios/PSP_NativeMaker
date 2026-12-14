#include "psp_nativemaker/scheduler.hpp"
#include "psp_nativemaker/umd.hpp"
#include "psp_nativemaker/firmware.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
using namespace psprecomp;
using namespace psp_nativemaker;
namespace psprecomp::module_callback {void register_generated_functions(Runtime &);}
namespace {
constexpr uint32_t entry=0x08804000,owner=0x08805000,notifier=0x08806000,mem=0x08808000,cbid=mem+16,sem=mem+20,sp=0x08890000;
void check(bool v,const char *msg){if(!v)throw std::runtime_error(msg);}
uint32_t call(Runtime &r,AllegrexContext &c,uint32_t nid,uint32_t a=0,uint32_t b=0,uint32_t d=0){c.set_gpr(4,a);c.set_gpr(5,b);c.set_gpr(6,d);r.invoke_import("ThreadManForUser",nid,c);c.pc+=4;return c.gpr[2];}
void create(Runtime &r,AllegrexContext &c){auto id=call(r,c,0xE81CAF8F,mem+32,entry,mem);check(id>0&&id<0x80000000,"create callback");r.memory().store32(cbid,id);}
void wait(Runtime &r,AllegrexContext &c){check(call(r,c,0x6D212BAC,r.memory().load32(sem),1)==0,"CB semaphore wait");}
void umd_wait(Runtime &r,AllegrexContext &c){auto id=r.memory().load32(cbid);c.set_gpr(4,id);r.invoke_import("sceUmdUser",0xaee7404d,c);check(c.gpr[2]==0,"register UMD callback");c.set_gpr(4,32);c.set_gpr(5,1000);r.invoke_import("sceUmdUser",0x4a9e5e29,c);c.pc+=4;check(c.gpr[2]==0,"UMD CB wait");}
uint32_t power_call(Runtime&r,AllegrexContext&c,uint32_t nid,uint32_t slot,uint32_t id=0){c.set_gpr(4,slot);c.set_gpr(5,id);r.invoke_import("scePower",nid,c);return c.gpr[2];}
void power_register(Runtime&r,AllegrexContext&c){auto id=r.memory().load32(cbid);check(power_call(r,c,0x04b7766e,32,id)==0x80000102,"invalid power slot");check(power_call(r,c,0x04b7766e,16,id)==0x80000023,"privileged slot");check(power_call(r,c,0x04b7766e,0,0)==0x80000100,"invalid callback");check(power_call(r,c,0x04b7766e,0xffffffff,id)==0,"auto power slot");check(power_call(r,c,0x04b7766e,0,id)==0x80000020,"occupied power slot");c.pc+=4;}
void power_first(Runtime&r,AllegrexContext&c){check(r.memory().load32(mem)==1&&r.memory().load32(mem+4)==0x10e4&&r.memory().load32(mem+8)==mem,"initial power notification");c.pc+=4;}
void power_changed(Runtime&r,AllegrexContext&c){check(r.memory().load32(mem)==1&&r.memory().load32(mem+4)==0x80&&r.memory().load32(mem+8)==mem,"changed power notification");check(power_call(r,c,0xdfa8baf8,0)==0,"unregister power");check(power_call(r,c,0xdb9d28dd,0)==0x80000025,"empty power slot");c.pc+=4;}
void verify_umd(Runtime&r,AllegrexContext&c){check(c.gpr[2]==0&&r.memory().load32(mem)==1&&r.memory().load32(mem+4)==0x36&&r.memory().load32(mem+8)==mem&&c.gpr[16]==0xdeadbeef,"UMD callback arguments and restored native context");c.pc+=4;}
void verify(Runtime &r,AllegrexContext &c){check(c.gpr[2]==0&&c.gpr[16]==0xdeadbeef&&c.gpr[29]==sp&&c.fpr_bits(0)==0x3f800000&&c.hi==123&&c.vfpu[7]==2.5f,"full context restored");check(r.memory().load32(mem)==2&&r.memory().load32(mem+4)==22&&r.memory().load32(mem+8)==mem,"generated callback arguments");check(call(r,c,0x2A3D44FF,r.memory().load32(cbid))==0,"notifications consumed");}
void done(Runtime &r,AllegrexContext &c){call(r,c,0xAA73C935,0);}
void notify1(Runtime &r,AllegrexContext &c){check(call(r,c,0xC11BA8C4,r.memory().load32(cbid),11)==0,"notify");}
void notify2(Runtime &r,AllegrexContext &c){check(call(r,c,0xC11BA8C4,r.memory().load32(cbid),22)==0,"notify 2");}
void signal(Runtime &r,AllegrexContext &c){check(call(r,c,0x3F53E640,r.memory().load32(sem),1)==0,"signal");}
void checkcb(Runtime &r,AllegrexContext &c){check(call(r,c,0x349D6D6C)==1,"check callback result");}
void checked(Runtime &r,AllegrexContext &c){check(c.gpr[2]==1&&c.gpr[16]==0xdeadbeef&&r.memory().load32(mem)==2,"check callback continuation");c.pc+=4;}
void cancel(Runtime &r,AllegrexContext &c){auto pc=c.pc;auto id=r.memory().load32(cbid);check(call(r,c,0xC11BA8C4,id,77)==0,"notify canceled");check(call(r,c,0xBA4051D6,id)==0,"cancel");check(call(r,c,0x349D6D6C)==0,"nothing pending");check(call(r,c,0xEDBA5844,id)==0,"delete");check(call(r,c,0xC11BA8C4,id,1)==0x800201a1,"deleted callback invalid");c.pc=pc+4;}
struct Fixture {Runtime r;std::shared_ptr<VirtualClock> clock=install_system_clock(r);std::shared_ptr<SyncObjects> sync=install_sync_objects(r);std::shared_ptr<Scheduler> s=install_scheduler(r,clock,sync,0x08900000,0x08910000);
Fixture(const char *path){auto elf=Elf32Image::from_file(path);ModuleLoader loader(r);loader.load("callback",elf,sha256_file(path));module_callback::register_generated_functions(r);r.memory().store8(mem+32,'c');r.memory().store32(sem,sync->create_sema(0,0,1));}
void add(uint32_t pc,uint32_t priority,std::initializer_list<Runtime::RecompiledFunction> functions){auto pos=pc;for(auto fn:functions){r.register_function(pos,fn,"host fixture");pos+=4;}AllegrexContext c{};c.pc=pc;c.gpr[29]=sp;c.gpr[16]=0xdeadbeef;c.hi=123;c.set_fpr_bits(0,0x3f800000);c.vfpu[7]=2.5f;check(s->adopt(c,priority)<0x80000000,"adopt");}
};
}
int main(int argc,char **argv){if(argc!=2)return 2;try{
 {Fixture f(argv[1]);f.add(owner,32,{create,wait,verify,done});check(f.s->run(2,1)==Scheduler::Result::Budget,"owner blocked");f.add(notifier,16,{notify1,notify2,signal,done});check(f.s->run(40,1)==Scheduler::Result::Complete,"callback wait complete");}
 {Fixture f(argv[1]);f.add(owner,32,{create,checkcb,checked,cancel,done});check(f.s->run(1,1)==Scheduler::Result::Budget,"created");f.add(notifier,16,{notify1,notify2,done});auto result=f.s->run(40,1);if(result!=Scheduler::Result::Complete)std::cerr<<static_cast<int>(result)<<" pc "<<std::hex<<f.r.cpu().pc<<" v0 "<<f.r.cpu().gpr[2]<<" reason "<<f.r.stop_reason()<<'\n';check(result==Scheduler::Result::Complete,"check callback complete");}
 {Fixture f(argv[1]);f.add(owner,32,{create,wait,verify,done});check(f.s->run(2,1)==Scheduler::Result::Budget,"owner blocked for external event");
 f.s->schedule_event(10,[&](Scheduler &s){check(s.notify_callback(f.r.memory().load32(cbid),11)==0,"external notify 1");});
 f.s->schedule_event(10,[&](Scheduler &s){check(s.notify_callback(f.r.memory().load32(cbid),22)==0,"external notify 2");});
 f.s->schedule_event(30,[&](Scheduler &){check(f.r.memory().load32(mem)==2,"callback ran before signal event");check(f.sync->signal(f.r.memory().load32(sem),1)==0,"external sema signal");});
 check(f.s->run(40,1)==Scheduler::Result::Complete,"external CB wait complete");}
 {Fixture f(argv[1]);auto u=install_umd(f.r,f.clock,f.s);f.add(owner,32,{create,umd_wait,verify_umd,done});check(f.s->run(2,1)==Scheduler::Result::Budget,"UMD callback blocked");f.s->schedule_event(10,[&](Scheduler&){u->set_medium(true);});check(f.s->run(40,1)==Scheduler::Result::Complete&&f.clock->now()<1000,"native UMD callback before wait return");}
 {Fixture f(argv[1]);auto power=install_firmware(f.r,f.clock,{},f.s);f.add(owner,32,{create,power_register,checkcb,power_first,checkcb,power_changed,done});
 check(f.s->run(2,1)==Scheduler::Result::Budget,"power registered");
 // Execute initial callback and its return before changing virtual power.
 for(unsigned n=0;n<30&&f.r.cpu().pc!=owner+16;++n)check(f.s->run(1,1)==Scheduler::Result::Budget,"power initial callback progress");
 check(f.r.cpu().pc==owner+16,"initial notification completed");power->set_power_status(0x80);check(f.s->run(40,1)==Scheduler::Result::Complete,"power callback completed");}
 std::cout<<"Generated Allegrex AOT callback, notification coalescing, semaphore CB wait, check, full continuation, cancel and delete passed\n";return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
