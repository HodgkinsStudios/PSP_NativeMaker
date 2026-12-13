#include "psp_nativemaker/scheduler.hpp"
#include <iostream>
#include <stdexcept>
using namespace psp_nativemaker;
using namespace psprecomp;
namespace {
constexpr uint32_t root=0x08804000, worker=0x08805000, trace=0x08808000, sem=trace+4;
void check(bool v,const char *msg){if(!v)throw std::runtime_error(msg);}
uint32_t call(Runtime &r, AllegrexContext &c,uint32_t n,uint32_t a=0,uint32_t b=0,uint32_t d=0){c.gpr[4]=a;c.gpr[5]=b;c.gpr[6]=d;r.invoke_import("ThreadManForUser",n,c);c.pc+=4;return c.gpr[2];}
void worker_wait(Runtime &r,AllegrexContext &c){r.memory().store32(trace,1);call(r,c,0x4E3A1105,r.memory().load32(sem),1);}
void worker_done(Runtime &r,AllegrexContext &c){check(c.gpr[2]==0,"suspended wait result");r.memory().store32(trace,2);call(r,c,0xAA73C935,123);}
void suspend(Runtime &r,AllegrexContext &c){check(r.memory().load32(trace)==1,"worker waited");check(call(r,c,0x9944F31F,c.gpr[16])==0,"suspend");}
void signal(Runtime &r,AllegrexContext &c){check(call(r,c,0x3F53E640,r.memory().load32(sem),1)==0,"signal");}
void duplicate_suspend(Runtime &r,AllegrexContext &c){check(r.memory().load32(trace)==1,"suspended worker did not run");check(call(r,c,0x9944F31F,c.gpr[16])==0x800201a3,"duplicate suspend");}
void resume(Runtime &r,AllegrexContext &c){check(call(r,c,0x75156E8F,c.gpr[16])==0,"resume");}
void check_exit(Runtime &r,AllegrexContext &c){check(r.memory().load32(trace)==2,"worker resumed");check(call(r,c,0x3B183E26,c.gpr[16])==123,"exit status");}
void exit_root(Runtime &r,AllegrexContext &c){call(r,c,0xAA73C935,0);}
void lock(Runtime &r,AllegrexContext &c){check(call(r,c,0x3AD58B8C)==1,"outer lock token");}
void lock_again(Runtime &r,AllegrexContext &c){check(call(r,c,0x3AD58B8C)==0,"nested lock token");}
void blocked_sleep(Runtime &r,AllegrexContext &c){check(call(r,c,0x9ACE131E)==0x800201a7,"locked sleep rejected");}
void unlock_inner(Runtime &r,AllegrexContext &c){check(call(r,c,0x27E22EC2,0)==0,"nested restore");}
void unlock_outer(Runtime &r,AllegrexContext &c){check(r.memory().load32(trace)==0,"dispatch lock retained across host slices");check(call(r,c,0x27E22EC2,1)==0,"outer restore");}
void worker_mark(Runtime &r,AllegrexContext &c){check(c.vfpu_ctrl[0]==0xe4u&&c.vfpu_ctrl[1]==0xe4u&&c.vfpu_ctrl[2]==0,"fresh worker prefixes");c.vfpu_ctrl[0]=0;c.vfpu_ctrl[1]=0;c.vfpu_ctrl[2]=0x100;r.memory().store32(trace,9);call(r,c,0xAA73C935,0);}
void terminate(Runtime &r,AllegrexContext &c){check(call(r,c,0x616403BA,c.gpr[16])==0,"terminate waiting thread");}
void terminated_status(Runtime &r,AllegrexContext &c){check(call(r,c,0x3B183E26,c.gpr[16])==0x800201ac,"terminated status");}
void terminate_delete(Runtime &r,AllegrexContext &c){check(call(r,c,0x383F7BCC,c.gpr[16])==0,"terminate delete");}
void missing_status(Runtime &r,AllegrexContext &c){check(call(r,c,0x3B183E26,c.gpr[16])==0x80020198,"deleted status");}
void shared_create(Runtime &r,AllegrexContext &c){
    c.gpr[4]=trace+16;c.gpr[5]=worker;c.gpr[6]=24;c.gpr[7]=0x1000;c.gpr[8]=0;c.gpr[9]=0;
    r.invoke_import("ThreadManForUser",0x446D8DE6,c);check(c.gpr[2]<0x80000000u,"shared worker create");c.gpr[16]=c.gpr[2];c.pc+=4;
}
void shared_heap(Runtime &r,AllegrexContext &c){
    c.gpr[4]=2;c.gpr[6]=0;c.gpr[7]=0xd000;r.invoke_import("SysMemUserForUser",0x237DBD4F,c);check(c.gpr[2]<0x80000000u,"heap competes with stacks");c.gpr[17]=c.gpr[2];c.pc+=4;
}
void shared_start(Runtime &r,AllegrexContext &c){check(call(r,c,0xF475845D,c.gpr[16])==0,"shared start");}
void shared_delete(Runtime &r,AllegrexContext &c){check(call(r,c,0x9FA03CD3,c.gpr[16])==0,"shared delete");}
void shared_free(Runtime &r,AllegrexContext &c){c.gpr[4]=c.gpr[17];r.invoke_import("SysMemUserForUser",0xB6D61D02,c);check(c.gpr[2]==0,"shared free");c.pc+=4;}
void attr_create(Runtime &r,AllegrexContext &c){
    c.gpr[4]=trace+16;c.gpr[5]=worker;c.gpr[6]=24;c.gpr[7]=0x1000;c.gpr[8]=c.gpr[20];c.gpr[9]=0;
    r.invoke_import("ThreadManForUser",0x446D8DE6,c);check(c.gpr[2]<0x80000000u,"stack attribute create");c.gpr[16]=c.gpr[2];c.pc+=4;
}
void attr_status(Runtime &r,AllegrexContext &c){
    r.memory().store32(trace+32,104);check(call(r,c,0x17C1684E,c.gpr[16],trace+32)==0,"stack status");
    c.gpr[17]=r.memory().load32(trace+32+48);check(c.gpr[17]==((c.gpr[20]&0x00400000)?0x08900000:0x0890f000),"allocation direction");
}
void attr_worker(Runtime &r,AllegrexContext &c){
    auto b=r.memory().load32(c.gpr[26]+0xc8);check(r.memory().load32(b+0x20)==(b==0x08900000?0x12345678u:0xffffffffu),"stack fill policy");r.memory().store32(b+0x24,0x87654321);call(r,c,0xAA73C935,0);
}
void attr_before_delete(Runtime &r,AllegrexContext &c){check(r.memory().load32(c.gpr[17]+0x24)==0x87654321,"dormant stack preserved");c.pc+=4;}
void attr_after_delete(Runtime &r,AllegrexContext &c){auto b=c.gpr[17];if(c.gpr[20]&0x00200000){for(unsigned j=0;j<0x1000;++j)check(r.memory().load8(b+j)==0,"clear stack on deletion");}else check(r.memory().load32(b+0x24)==0x87654321,"ordinary deletion does not clear");c.pc+=4;}
struct Fixture {Runtime r;std::shared_ptr<VirtualClock> clock=install_system_clock(r);std::shared_ptr<SyncObjects> sync=install_sync_objects(r);std::shared_ptr<Scheduler> s=install_scheduler(r,clock,sync,0x08900000,0x08910000);Fixture(){r.memory().store32(sem,sync->create_sema(0,0,1));}uint32_t add(uint32_t pc,uint32_t prio,std::initializer_list<Runtime::RecompiledFunction> functions,uint32_t target=0){auto p=pc;for(auto fn:functions){r.register_function(p,fn,"fixture");p+=4;}AllegrexContext c{};c.pc=pc;c.gpr[16]=target;return s->adopt(c,prio);}};
}
int main(){try{
 {Fixture f;auto id=f.add(worker,24,{worker_wait,worker_done});f.add(root,32,{suspend,signal,duplicate_suspend,resume,check_exit,exit_root},id);check(f.s->run(30,1)==Scheduler::Result::Complete,"suspend/wait complete");}
 {Fixture f;f.add(root,24,{lock,lock_again,blocked_sleep,unlock_inner,unlock_outer,exit_root});check(f.s->run(1,1)==Scheduler::Result::Budget,"first slice");f.add(worker,8,{worker_mark});check(f.s->run(30,1)==Scheduler::Result::Complete,"dispatch lock complete");check(f.r.memory().load32(trace)==9,"higher priority thread eventually runs");}
 {Fixture f;auto id=f.add(worker,24,{worker_wait,worker_done});f.add(root,32,{terminate,terminated_status,terminate_delete,missing_status,exit_root},id);check(f.s->run(30,1)==Scheduler::Result::Complete,"terminate complete");check(!f.s->context(id),"deleted context");check(f.r.memory().load32(trace)==1,"terminated waiter never resumed");}
 {Runtime r;r.set_psp_eabi();auto p=install_user_partition(r,0x08900000,0x08910000);auto clock=install_system_clock(r);auto sync=install_sync_objects(r);auto sched=install_scheduler(r,clock,sync,p);
  auto private_id=p->allocate(256,Allocation::High,0,BlockOwner::ThreadStack);check(private_id.has_value(),"protected allocation");auto &c=r.cpu();c.gpr[4]=*private_id;r.invoke_import("SysMemUserForUser",0x9D9A5BA1,c);check(c.gpr[2]==0,"protected address hidden");r.invoke_import("SysMemUserForUser",0xB6D61D02,c);check(c.gpr[2]==0x800200CBu,"protected free denied");check(p->release(*private_id,BlockOwner::ThreadStack),"owner release");
  r.memory().store8(trace+16,'w');r.memory().store8(trace+17,0);auto pc=root;for(auto fn:{shared_create,shared_heap,shared_start,shared_start,shared_delete,shared_free,exit_root}){r.register_function(pc,fn,"shared fixture");pc+=4;}r.register_function(worker,worker_mark,"worker");AllegrexContext entry{};entry.pc=root;auto id=sched->adopt_allocated_entry(entry,32,0x2000,{});check(id<0x80000000u&&p->total_free()==0xe000,"allocated root");check(sched->run(30,1)==Scheduler::Result::Complete,"shared run");check(r.memory().load32(trace)==9,"shared worker executed");check(p->max_free()==0x10000&&p->total_free()==0x10000&&!sched->context(id),"all allocations coalesced");}
 for(auto attr:{0x00700000u,0u}){Runtime r;r.set_psp_eabi();auto p=install_user_partition(r,0x08900000,0x08910000);auto clk=install_system_clock(r);auto sy=install_sync_objects(r);auto sched=install_scheduler(r,clk,sy,p);r.memory().store32(0x08900020,0x12345678);r.memory().store32(0x0890f020,0x12345678);r.memory().store8(trace+16,'w');r.memory().store8(trace+17,0);auto pc=root;for(auto fn:{attr_create,attr_status,shared_start,attr_before_delete,shared_delete,attr_after_delete,exit_root}){r.register_function(pc,fn,"stack attributes");pc+=4;}r.register_function(worker,attr_worker,"stack attribute worker");AllegrexContext c{};c.pc=root;c.gpr[20]=attr;sched->adopt(c,32);check(sched->run(30,1)==Scheduler::Result::Complete,"stack attributes complete");check(p->total_free()==0x10000,"stack freed");}
 std::cout<<"Suspend/wait/resume, nested dispatch lock, blocked sleep, termination and exit status passed\n";return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
