#include "psp_nativemaker/scheduler.hpp"
#include <stdexcept>
#include <iostream>
using namespace psp_nativemaker;
using namespace psprecomp;
namespace {
constexpr std::uint32_t root=0x08804000,worker=0x08805000,sp=0x08809000,sem_addr=0x08808000,evt_addr=sem_addr+4,timeout_addr=sem_addr+8,name_addr=sem_addr+12,arg_addr=sem_addr+48,out_addr=sem_addr+64,trace=sem_addr+80;
void check(bool b,const char *s){if(!b)throw std::runtime_error(s);}
void call(Runtime &r,AllegrexContext &c,std::uint32_t nid,std::uint32_t a=0,std::uint32_t b=0,std::uint32_t d=0,std::uint32_t e=0){c.gpr[4]=a;c.gpr[5]=b;c.gpr[6]=d;c.gpr[7]=e;r.invoke_import("ThreadManForUser",nid,c);c.pc+=4;}
void root_create(Runtime &r,AllegrexContext &c){r.memory().store32(sp+16,r.psp_eabi()?0xffffffffu:0x80004000);r.memory().store32(sp+20,r.psp_eabi()?0xffffffffu:0);c.gpr[8]=0x80004000;c.gpr[9]=0;call(r,c,0x446D8DE6,name_addr,worker,24,4096);check(c.gpr[2]<0x80000000,"thread creation");c.gpr[16]=c.gpr[2];}
void root_start(Runtime &r,AllegrexContext &c){call(r,c,0xF475845D,c.gpr[16],4,arg_addr);check(c.gpr[2]==0,"thread start");}
void root_signal(Runtime &r,AllegrexContext &c){check(r.memory().load32(trace)==1,"higher-priority worker ran before root");call(r,c,0x3F53E640,r.memory().load32(sem_addr),1);check(c.gpr[2]==0,"sema signal");}
void root_event(Runtime &r,AllegrexContext &c){check(r.memory().load32(trace)==2,"sema waiter resumed");call(r,c,0x1FB15A32,r.memory().load32(evt_addr),4);}
void root_join(Runtime &r,AllegrexContext &c){check(r.memory().load32(trace)==3,"event waiter resumed");call(r,c,0x278C0DF5,c.gpr[16],0);}
void root_delete(Runtime &r,AllegrexContext &c){check(r.memory().load32(trace)==4 && c.gpr[2]==0,"join and timeout");call(r,c,0x9FA03CD3,c.gpr[16]);check(c.gpr[2]==0,"delete dormant");}
void root_exit(Runtime &r,AllegrexContext &c){call(r,c,0xAA73C935,0);}
void worker_wait(Runtime &r,AllegrexContext &c){check(c.vfpu_ctrl[0]==0xe4u&&c.vfpu_ctrl[1]==0xe4u&&c.vfpu_ctrl[2]==0,"fresh thread prefixes");c.vfpu_ctrl[0]=0;c.vfpu_ctrl[1]=0x123e4;c.vfpu_ctrl[2]=0x100;check(c.gpr[4]==4 && r.memory().load32(c.gpr[5])==0x12345678 && c.gpr[29]>0x08900000,"stack args copied");const auto k=c.gpr[26];check(k&&c.gpr[29]+64==c.gpr[5]&&c.gpr[5]+16==k&&c.gpr[30]==c.gpr[29],"PSP thread frame");check(r.memory().load32(k+4)==0&&r.memory().load32(k+0xc0)!=0&&r.memory().load32(r.memory().load32(k+0xc8))==r.memory().load32(k+0xc0)&&r.memory().load32(k+0xf8)==0xffffffffu&&r.memory().load32(k+0xfc)==0xffffffffu,"PSP thread metadata");r.memory().store32(k+4,0x12345678);c.gpr[17]=0x1234;c.fpr[5]=3.25f;c.vfpu[11]=7.5f;r.memory().store32(trace,1);call(r,c,0x4E3A1105,r.memory().load32(sem_addr),1,0);}
void worker_event(Runtime &r,AllegrexContext &c){check(c.gpr[2]==0 && r.memory().load32(c.gpr[26]+4)==0x12345678 && c.gpr[17]==0x1234 && c.fpr[5]==3.25f && c.vfpu[11]==7.5f&&c.vfpu_ctrl[0]==0&&c.vfpu_ctrl[1]==0x123e4&&c.vfpu_ctrl[2]==0x100,"full context restored");r.memory().store32(trace,2);r.memory().store32(c.gpr[29]+16,r.psp_eabi()?0xffffffffu:0);c.gpr[8]=0;call(r,c,0x402FCF22,r.memory().load32(evt_addr),4,0x20,out_addr);}
void worker_delay(Runtime &r,AllegrexContext &c){check(c.gpr[2]==0&&r.memory().load32(out_addr)==4,"event output");r.memory().store32(trace,3);call(r,c,0xCEADEB47,10);}
void worker_timeout(Runtime &r,AllegrexContext &c){check(c.gpr[2]==0,"delay result");r.memory().store32(timeout_addr,7);call(r,c,0x4E3A1105,r.memory().load32(sem_addr),1,timeout_addr);}
void worker_exit(Runtime &r,AllegrexContext &c){check(c.gpr[2]==0x800201a8&&r.memory().load32(timeout_addr)==0,"timeout result");r.memory().store32(trace,4);c.pc=c.gpr[31];}
void sleep(Runtime &r,AllegrexContext &c){call(r,c,0x9ACE131E);}
void wake(Runtime &r,AllegrexContext &c){call(r,c,0xD59EAD2F,c.gpr[16]);check(c.gpr[2]==0,"wake");}
void wait_dead(Runtime &r,AllegrexContext &c){call(r,c,0x4E3A1105,r.memory().load32(sem_addr),1,0);}
void delete_sema(Runtime &r,AllegrexContext &c){call(r,c,0x28B6489C,r.memory().load32(sem_addr));}
void check_deleted(Runtime &r,AllegrexContext &c){check(c.gpr[2]==0x800201b5,"deleted wait result");root_exit(r,c);}
}
int main(){try{
    for(bool eabi:{false,true}){Runtime r;r.set_psp_eabi(eabi);auto clock=install_system_clock(r);auto sync=install_sync_objects(r);auto s=install_scheduler(r,clock,sync,0x08900000,0x08910000);
    r.memory().store32(sem_addr,sync->create_sema(0,0,1));r.memory().store32(evt_addr,sync->create_event(0,0));r.memory().store32(name_addr,0x006d7452);r.memory().store32(arg_addr,0x12345678);
    unsigned signals=0,pending=0,completions=0,timeouts=0;
    const auto semid=r.memory().load32(sem_addr);
    r.observe_registered_hle([&](std::string_view lib,std::uint32_t nid,std::uint32_t,std::uint32_t a0,std::uint32_t a1,std::uint32_t result,bool stopped){
        check(!stopped,"diagnostic unexpectedly stopped");if(lib!="ThreadManForUser")return;
        if(nid==0x3F53E640u){check(a0==semid&&a1==1&&result==0&&!s->current_wait_pending(),"signal observation");++signals;}
        if(nid==0x4E3A1105u){check(a0==semid&&a1==1&&result==0&&s->current_wait_pending(),"provisional wait observation");++pending;}
    });
    s->set_wait_observer([&](auto id,auto kind,auto object,auto result){if(kind!="sema")return;check(id!=0&&object==semid,"wait object identity");if(result==0)++completions;else if(result==0x800201a8)++timeouts;else check(false,"unexpected wait result");});
    Runtime::RecompiledFunction root_f[]={root_create,root_start,root_signal,root_event,root_join,root_delete,root_exit},worker_f[]={worker_wait,worker_event,worker_delay,worker_timeout,worker_exit};
    for(unsigned i=0;i<7;++i)r.register_function(root+4*i,root_f[i],"root");for(unsigned i=0;i<5;++i)r.register_function(worker+4*i,worker_f[i],"worker");
    AllegrexContext c{};c.pc=root;c.gpr[29]=sp;auto id=s->adopt(c,32);check(id<0x80000000,"adopt");check(s->run(100,8)==Scheduler::Result::Complete,"scheduler completed");check(clock->now()>=17&&s->context(id)->gpr[2]==0,"clock and root result");check(signals==1&&pending==2&&completions==1&&timeouts==1,"trace counts");auto sems=sync->snapshot_semaphores();check(sems.size()==1&&sems[0].id==semid&&sems[0].count==0&&sems[0].max==1,"read-only semaphore snapshot");
    Runtime r2;auto c2=install_system_clock(r2);auto y=install_sync_objects(r2);auto t=install_scheduler(r2,c2,y,0x08900000,0x08910000);r2.register_function(root,sleep,"sleep");r2.register_function(root+4,root_exit,"exit");r2.register_function(worker,wake,"wake");r2.register_function(worker+4,root_exit,"exit");AllegrexContext a{};a.pc=root;auto aid=t->adopt(a,24);check(t->run(10)==Scheduler::Result::Deadlock,"deadlock explicit");auto snapshot=t->snapshot_threads();check(snapshot.size()==1&&snapshot[0].id==aid&&snapshot[0].state==Scheduler::State::Waiting&&snapshot[0].wait_kind=="sleep"&&snapshot[0].priority==24&&snapshot[0].pc==root+4,"waiting thread snapshot");a.pc=worker;a.gpr[16]=aid;t->adopt(a,32);check(t->run(20)==Scheduler::Result::Complete,"wakeup resumes sleeping thread");check(c2->now()<clock->now(),"instance clock isolation");
    Runtime r3;auto c3=install_system_clock(r3);auto z=install_sync_objects(r3);auto u=install_scheduler(r3,c3,z,0x08900000,0x08910000);r3.memory().store32(sem_addr,z->create_sema(0,0,1));r3.register_function(root,wait_dead,"wait");r3.register_function(root+4,check_deleted,"deleted result");r3.register_function(worker,delete_sema,"delete");r3.register_function(worker+4,root_exit,"exit");a.pc=root;u->adopt(a,24);a.pc=worker;u->adopt(a,32);check(u->run(20)==Scheduler::Result::Complete,"deletion wakes waiter");
    { Runtime nr;nr.set_psp_eabi(eabi);auto nc=install_system_clock(nr);auto ns=install_sync_objects(nr);auto nt=install_scheduler(nr,nc,ns,0x08900000,0x08910000);
        nr.memory().store32(name_addr,0x006d7452);
        nr.register_function(root,root_create,"create");
        nr.register_function(root+4,[](Runtime&r,AllegrexContext&c){call(r,c,0xF475845D,c.gpr[16],0xffffffffu,0);check(c.gpr[2]==0x800200d2u,"negative argument size rejected");},"negative");
        nr.register_function(root+8,[](Runtime&r,AllegrexContext&c){call(r,c,0xF475845D,c.gpr[16],4,1);check(c.gpr[2]==0x800200d2u,"invalid non-null pointer rejected");},"bad pointer");
        nr.register_function(root+12,[](Runtime&r,AllegrexContext&c){call(r,c,0xF475845D,c.gpr[16],0x10000,arg_addr);check(c.gpr[2]==0x800200d2u,"oversized actual arguments rejected");},"oversize");
        nr.register_function(root+16,[](Runtime&r,AllegrexContext&c){call(r,c,0xF475845D,c.gpr[16],4,0);check(c.gpr[2]==0,"null argument block accepted");},"null block");
        nr.register_function(root+20,[](Runtime&r,AllegrexContext&c){check(r.memory().load32(trace)==1,"null-argument worker executed");root_exit(r,c);},"exit");
        nr.register_function(worker,[](Runtime&r,AllegrexContext&c){check(c.gpr[4]==0&&c.gpr[5]==0,"null block clears both argument registers");r.memory().store32(trace,1);c.pc=c.gpr[31];},"null worker");
        AllegrexContext q{};q.pc=root;q.gpr[29]=sp;nt->adopt(q,32);check(nt->run(100,8)==Scheduler::Result::Complete,"null argument lifecycle");
    }
    if(eabi){
        Runtime cb;cb.set_psp_eabi();auto cc=install_system_clock(cb);auto cs=install_sync_objects(cb);auto sc=install_scheduler(cb,cc,cs,0x08900000,0x08910000);
        cb.register_hle("FixtureEabi",1,[sc](Runtime&,AllegrexContext&c){Scheduler::NativeCall call{};call.entry=worker;call.arg_count=5;call.args={1,2,3,4,5};check(sc->call_native(call,[](std::uint32_t ret)->Scheduler::NativeCallResult{return ret;}),"native EABI continuation");c.gpr[2]=0;});
        cb.register_function(root,[](Runtime&r,AllegrexContext&c){r.invoke_import("FixtureEabi",1,c);c.pc=0xfffffff0u;},"EABI caller");
        cb.register_function(worker,[](Runtime&r,AllegrexContext&c){check(c.gpr[4]==1&&c.gpr[7]==4&&c.gpr[8]==5,"EABI callback registers");check(r.memory().load32(c.gpr[29]+16)==0x5a5a5a5au,"EABI callback left stack slot intact");c.gpr[2]=91;c.pc=c.gpr[31];},"EABI callback");
        cb.memory().store32(sp-64+16,0x5a5a5a5au);AllegrexContext q{};q.pc=root;q.gpr[29]=sp;auto cid=sc->adopt(q,32);check(sc->run(30,8)==Scheduler::Result::Complete&&sc->context(cid)->gpr[2]==91,"EABI callback return");
    }
    }
    std::cout<<"Scheduler lifecycle, priority, register context, stack, sema/event wait, join, delay, timeout, deadlock, wakeup, deletion, instance clocks passed\n";return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
