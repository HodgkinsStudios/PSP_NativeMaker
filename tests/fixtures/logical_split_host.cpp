#include "psp_nativemaker/scheduler.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_logical_ref {void register_generated_functions(Runtime &);}
namespace psprecomp::module_logical_raw {void register_generated_functions(Runtime &);}
namespace psprecomp::module_logical_split {void register_generated_functions(Runtime &);}
namespace psprecomp::module_logical_split4 {void register_generated_functions(Runtime &);}
namespace psprecomp::module_jr_ref {void register_generated_functions(Runtime &);}
namespace psprecomp::module_jr_split {void register_generated_functions(Runtime &);}
using namespace psprecomp;
using namespace psp_nativemaker;
using Reg=void(*)(Runtime &);
constexpr uint32_t dest=0x08806000, ret=0x08805000;
void check(bool ok,const char*why){if(!ok)throw std::runtime_error(why);}
struct Test {
 Runtime r;
 std::shared_ptr<VirtualClock> clock;
 std::shared_ptr<Scheduler> scheduler;
 int a,b;
 Test(const char *file,Reg reg,bool scheduled=true){
   auto elf=Elf32Image::from_file(file);ModuleLoader loader(r);loader.load("logical",elf,sha256_file(file));reg(r);
   if(!scheduled){r.cpu().pc=elf.runtime_entry();return;}
   clock=install_system_clock(r);auto sync=install_sync_objects(r);scheduler=install_scheduler(r,clock,sync,0x08900000,0x08910000);
   r.register_function(ret,[](auto &rt,auto &c){c.set_gpr(4,0);rt.invoke_import("ThreadManForUser",0xAA73C935,c);},"thread exit");
   AllegrexContext c{};c.pc=elf.runtime_entry();c.gpr[4]=dest;c.gpr[16]=ret;c.gpr[31]=ret;
   a=scheduler->adopt(c,32);c.gpr[4]=dest+4;b=scheduler->adopt(c,32);
 }
};
void same(const std::optional<AllegrexContext> &a,const std::optional<AllegrexContext> &b){
 check(bool(a)==bool(b),"context lifetime differs");if(!a)return;
 check(a->pc==b->pc&&a->gpr==b->gpr&&a->hi==b->hi&&a->lo==b->lo&&a->fpr==b->fpr&&a->fcr31==b->fcr31&&a->vfpu==b->vfpu&&a->vfpu_ctrl==b->vfpu_ctrl,"architectural state differs");
}
int main(int argc,char **argv){if(argc!=3)return 2;try{
 using R=Scheduler::Result;
 for(unsigned budget:{1u,2u,3u,64u}){
   Test ref(argv[1],module_logical_ref::register_generated_functions), split(argv[1],module_logical_split::register_generated_functions), split4(argv[1],module_logical_split4::register_generated_functions);
   bool completed=false;
   for(unsigned slice=0;slice<30;++slice){
      auto a=ref.scheduler->run(1,budget,7),b=split.scheduler->run(1,budget,7),c=split4.scheduler->run(1,budget,7);
      check(a==b&&a==c,"scheduler result differs");check(ref.clock->now()==split.clock->now()&&ref.clock->now()==split4.clock->now(),"guest time differs");
      same(ref.scheduler->context(ref.a),split.scheduler->context(split.a));same(ref.scheduler->context(ref.b),split.scheduler->context(split.b));
      same(ref.scheduler->context(ref.a),split4.scheduler->context(split4.a));same(ref.scheduler->context(ref.b),split4.scheduler->context(split4.b));
      for(auto p:{dest,dest+4})check(ref.r.memory().load32(p)==split.r.memory().load32(p)&&ref.r.memory().load32(p)==split4.r.memory().load32(p),"memory ordering differs");
      if(a==R::Complete){completed=true;break;}check(a==R::Budget,"unexpected scheduler result");
   }
   check(completed&&ref.r.memory().load32(dest)==10&&ref.r.memory().load32(dest+4)==10,"expected guest computation");
 }
 // Reproduce the original flaw: the raw physical split consumes an outer
 // scheduler quantum at the JAL edge; the reference executes the callee.
 Test ref(argv[1],module_logical_ref::register_generated_functions),raw(argv[1],module_logical_raw::register_generated_functions);
 check(ref.scheduler->run(1,64,7)==R::Budget&&raw.scheduler->run(1,64,7)==R::Budget,"raw split setup");
 check(ref.r.memory().load32(dest)==10&&raw.r.memory().load32(dest)==0,"raw split did not reproduce extra yield");
 // A computed jump to a physical-only label must still unwind and fault
 // like the original (it was never a registered logical guest entry).
 for(auto reg:{module_logical_ref::register_generated_functions,module_logical_split4::register_generated_functions}){
   Test bad(argv[1],reg,false);bad.r.enable_scheduled_execution();bad.r.cpu().gpr[16]=0x08804004;bad.r.cpu().gpr[4]=dest;
   check(bad.r.step_scheduled(64)&&bad.r.cpu().pc==0x08804004,"computed nonentry must unwind");
   check(!bad.r.step_scheduled(64)&&bad.r.stopped(),"computed nonentry must not become executable");
 }
 // The 2048 JR cap must be charged across physical segment transitions,
 // including when the block budget is much larger than the transfer cap.
 for(auto reg:{module_jr_ref::register_generated_functions,module_jr_split::register_generated_functions}){
   Test loop(argv[2],reg,false);loop.r.enable_scheduled_execution();loop.r.cpu().gpr[17]=0x08804008;loop.r.cpu().gpr[18]=0x08804010;
   check(loop.r.step_scheduled(4096)&&loop.r.cpu().gpr[8]==2048&&loop.r.cpu().pc==0x08804010,"logical JR cap differs");
   check(loop.r.step_scheduled(4096)&&loop.r.cpu().gpr[8]==4096&&loop.r.cpu().pc==0x08804010,"logical JR cap resume differs");
 }
 // Physical-only synthetic labels are not exposed as registered entry PCs.
 Test unscheduled(argv[1],module_logical_split4::register_generated_functions,false);
 check(!unscheduled.r.has_function(0x08804004),"physical continuation registered as external entry");
 unscheduled.r.run(0x08804000,1);check(unscheduled.r.stop_reason()=="Logical split AOT requires scheduled execution","unscheduled rejection");
 std::cout<<"Logical split: exact per-slice state, memory, time for 4 budgets and 2 physical spans; raw divergence reproduced\n";return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
