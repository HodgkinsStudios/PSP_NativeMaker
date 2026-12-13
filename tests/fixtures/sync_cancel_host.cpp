#include "psp_nativemaker/scheduler.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
using namespace psp_nativemaker;using namespace psprecomp;
namespace psprecomp::module_sync_cancel_fixture{void register_generated_functions(Runtime&);}
namespace {
constexpr unsigned root=0x08804000,waiter=0x08805000,control=0x08806000,cb=0x08807000,p=0x08808000,sp=0x08890000;
constexpr unsigned sem=p,evt=p+4,timeout=p+8,out=p+12,num=p+16,buf=p+32,tid=p+96,callback=p+100,name=p+128,marker=p+164;
constexpr unsigned canceled=0x800201a9, sentinel=0xfffffff0;
void check(bool x,const char*m){if(!x)throw std::runtime_error(m);}
unsigned call(Runtime&r,AllegrexContext&c,unsigned n,unsigned a=0,unsigned b=0,unsigned d=0,unsigned e=0){c.gpr[4]=a;c.gpr[5]=b;c.gpr[6]=d;c.gpr[7]=e;r.invoke_import("ThreadManForUser",n,c);return c.gpr[2];}
void finish(Runtime&,AllegrexContext&c){c.pc=sentinel;}
void wait_sem(Runtime&r,AllegrexContext&c){check(call(r,c,0x4e3a1105,r.memory().load32(sem),2,c.gpr[16]?timeout:0)==0,"block on sema");c.pc+=4;}
void check_cancel(Runtime&,AllegrexContext&c){check(c.gpr[2]==canceled,"wait cancelled result");c.pc=sentinel;}
void wait_evt(Runtime&r,AllegrexContext&c){c.gpr[8]=timeout;check(call(r,c,0x402fcf22,r.memory().load32(evt),2,0,out)==0,"event block");c.pc+=4;}
void check_evt(Runtime&r,AllegrexContext&c){check(c.gpr[2]==canceled&&r.memory().load32(out)==0x12,"event cancel pattern and result");c.pc=sentinel;}
void inspect_sem(Runtime&r,AllegrexContext&c){auto&m=r.memory();auto id=m.load32(sem);m.store32(buf,56);m.store32(buf+56,0xabcdef01);check(call(r,c,0xbc6febc5,id,buf)==0&&m.load32(buf)==56&&m.load8(buf+4)=='S'&&m.load32(buf+36)==0x100&&m.load32(buf+40)==1&&m.load32(buf+44)==1&&m.load32(buf+48)==3&&m.load32(buf+52)==2&&m.load32(buf+56)==0xabcdef01,"sema status and two waiters");
 m.store32(num,77);check(call(r,c,0x8ffdf9a2,id,4,num)==0x800201bd&&m.load32(num)==77,"invalid reset count atomic");check(call(r,c,0x8ffdf9a2,id,2,1)==0x800200d3,"invalid cancel output");m.store32(buf,56);check(call(r,c,0xbc6febc5,id,buf)==0&&m.load32(buf+44)==1&&m.load32(buf+52)==2,"invalid cancels preserve count/waiters");check(call(r,c,0x9944f31f,m.load32(tid))==0,"suspend waiting thread");c.pc=sentinel;}
void resume_sem(Runtime&r,AllegrexContext&c){auto&m=r.memory();auto id=m.load32(sem);m.store32(buf,56);check(call(r,c,0xbc6febc5,id,buf)==0&&m.load32(buf+44)==3&&m.load32(buf+52)==0&&m.load32(num)==2,"reset count and cancellation output");check(m.load32(timeout)<1000&&m.load32(timeout)>0,"remaining timeout written");check(call(r,c,0x75156e8f,m.load32(tid))==0,"resume suspended cancelled waiter");check(call(r,c,0x58b1f937,id,2)==0,"consume reset count");check(call(r,c,0x8ffdf9a2,id,0xffffffff,num)==0&&m.load32(num)==0,"negative resets to initial");m.store32(buf,56);check(call(r,c,0xbc6febc5,id,buf)==0&&m.load32(buf+44)==1,"initial restored");m.store32(buf,40);m.store32(buf+40,0xfeedface);check(call(r,c,0xbc6febc5,id,buf)==0&&m.load32(buf+40)==0xfeedface,"partial status write");m.store32(buf,57);check(call(r,c,0xbc6febc5,id,buf)==0x800201bc,"oversize rejected");c.pc=sentinel;}
void cancel_evt(Runtime&r,AllegrexContext&c){auto&m=r.memory();auto id=m.load32(evt);m.store32(buf,52);check(call(r,c,0xa66b0120,id,buf)==0&&m.load32(buf+40)==1&&m.load32(buf+44)==1&&m.load32(buf+48)==1,"event status waiting");check(call(r,c,0xcd203292,id,0x12,num)==0&&m.load32(num)==1,"cancel event");m.store32(buf,52);check(call(r,c,0xa66b0120,id,buf)==0&&m.load32(buf+44)==0x12&&m.load32(buf+48)==0,"event reset before wake");check(call(r,c,0xcd203292,0xffffffff,0,num)==0x8002019a&&m.load32(num)==1,"unknown event leaves count");c.pc=sentinel;}
void create_cb(Runtime&r,AllegrexContext&c){auto id=call(r,c,0xe81caf8f,name,cb,0);check(id>0&&id<0x80000000,"create callback");r.memory().store32(callback,id);c.pc+=4;}
void wait_cb(Runtime&r,AllegrexContext&c){check(call(r,c,0x6d212bac,r.memory().load32(sem),2,0)==0,"CB wait");c.pc+=4;}
void callback_cancel(Runtime&r,AllegrexContext&c){auto&m=r.memory();auto id=m.load32(sem);check(call(r,c,0x8ffdf9a2,id,2,num)==0&&m.load32(num)==1,"callback cancels own saved wait");m.store32(marker,0xbeef);c.gpr[2]=0;c.pc=c.gpr[31];}
void check_cb(Runtime&r,AllegrexContext&c){check(c.gpr[2]==canceled&&r.memory().load32(marker)==0xbeef&&c.gpr[29]==sp,"cancelled saved context restored");c.pc=sentinel;}
struct F{Runtime r;std::shared_ptr<VirtualClock> clock=install_system_clock(r);std::shared_ptr<SyncObjects> sync=install_sync_objects(r);std::shared_ptr<Scheduler> s=install_scheduler(r,clock,sync,0x08900000,0x08910000);
 F(){r.set_psp_eabi();auto&m=r.memory();m.store8(name,'S');m.store8(name+1,0);AllegrexContext c{};c.gpr[8]=0;auto semid=call(r,c,0xd6da4ba1,name,0x100,1,3);check(semid>0&&semid<0x80000000,"named semaphore");m.store32(sem,semid);auto eventid=call(r,c,0x55c20a00,name,0x200,1,0);check(eventid>0&&eventid<0x80000000,"named event");m.store32(evt,eventid);m.store32(timeout,1000);}
 unsigned add(unsigned pc,unsigned prio,std::initializer_list<Runtime::RecompiledFunction> fns,unsigned v=0){auto n=pc;for(auto fn:fns){r.register_function(n,fn,"sync fixture");n+=4;}AllegrexContext c{};c.pc=pc;c.gpr[16]=v;c.gpr[29]=sp;c.gpr[31]=sentinel;return s->adopt(c,prio);}
};}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 {F f;auto& m=f.r.memory();auto a=f.add(waiter,16,{wait_sem,check_cancel},1);auto b=f.add(waiter+0x100,24,{wait_sem,check_cancel});m.store32(tid,a);check(f.s->run(2,1)==Scheduler::Result::Budget,"two waiters blocked");f.add(control,32,{inspect_sem});check(f.s->run(1,1)==Scheduler::Result::Budget,"inspect and suspend");
 auto image=Elf32Image::from_file(argv[1]);ModuleLoader loader(f.r);loader.load("sync_cancel",image,sha256_file(argv[1]),root);module_sync_cancel_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"generated cancel import linked");AllegrexContext c{};c.pc=root;c.gpr[4]=m.load32(sem);c.gpr[5]=3;c.gpr[6]=num;c.gpr[29]=sp;c.gpr[31]=sentinel;auto id=f.s->adopt(c,32);auto state=f.s->run(20,1);check(state==Scheduler::Result::Deadlock&&f.s->context(id)->gpr[2]==0&&f.s->context(b)->gpr[2]==canceled,"native cancel plus suspended waiter");f.add(control+0x100,32,{resume_sem});check(f.s->run(20,1)==Scheduler::Result::Complete&&f.s->context(a)->gpr[2]==canceled,"suspended cancellation resumes");}
 {F f;f.add(waiter,16,{wait_evt,check_evt});f.add(control,32,{cancel_evt});check(f.s->run(20,1)==Scheduler::Result::Complete,"event cancellation");}
 {F f;f.r.register_function(cb,callback_cancel,"callback");f.add(waiter,16,{create_cb,wait_cb,check_cb});check(f.s->run(2,1)==Scheduler::Result::Budget,"callback waiter blocked");check(f.s->notify_callback(f.r.memory().load32(callback),7)==0,"notify callback");check(f.s->run(20,1)==Scheduler::Result::Complete,"callback cancellation continuation");}
 std::cout<<"Four sync APIs: named status ABI, bounded buffers, native cancellation, timeout, suspended waiter, event pattern and callback continuation passed\n";return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
