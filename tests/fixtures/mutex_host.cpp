#include "psp_nativemaker/scheduler.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
using namespace psp_nativemaker; using namespace psprecomp;
namespace psprecomp::module_mutex_fixture {void register_generated_functions(Runtime&);}
namespace {
constexpr unsigned root=0x08804000,owner=0x08805000,waiter=0x08806000,other=0x08807000,p=0x08808000,sp=0x08890000,sentinel=0xfffffff0;
constexpr unsigned mid=p,tid=p+4,buf=p+32,name=p+96,timeout=p+100,flag=p+104,num=p+108,cbid=p+112;
constexpr unsigned create=0xb7d098c6,del=0xf8170fbe,lock=0xb011b11f,lockcb=0x5bf4dd27,trylock=0x0ddcd2c9,unlock=0x6b30100f,cancel=0x87d9223c,status=0xa9c2cb9a;
void ck(bool ok,const char *message){if(!ok)throw std::runtime_error(message);}
unsigned call(Runtime&r,AllegrexContext&c,unsigned n,unsigned a=0,unsigned b=0,unsigned d=0,unsigned e=0){c.gpr[4]=a;c.gpr[5]=b;c.gpr[6]=d;c.gpr[7]=e;r.invoke_import("ThreadManForUser",n,c);return c.gpr[2];}
unsigned id(Runtime&r){return r.memory().load32(mid);}
void inspect(Runtime&r,AllegrexContext&c,unsigned count,unsigned who,unsigned waiting){auto&m=r.memory();m.store32(buf,56);m.store32(buf+56,0xdeadbeef);ck(call(r,c,status,id(r),buf)==0&&m.load32(buf)==56&&m.load8(buf+4)=='M'&&m.load32(buf+44)==count&&m.load32(buf+48)==who&&m.load32(buf+52)==waiting&&m.load32(buf+56)==0xdeadbeef,"mutex status");}
void make_owner(Runtime&r,AllegrexContext&c){auto&m=r.memory();auto attr=c.gpr[16];auto n=call(r,c,create,name,attr,1);ck(n>0&&n<0x80000000,"create mutex");m.store32(mid,n);ck(call(r,c,0x57cf62dd,n)==12,"UID type");inspect(r,c,1,m.load32(tid),0);ck(call(r,c,trylock,n,0)==0x800201bd,"zero count");if(attr&0x200){ck(call(r,c,trylock,n,2)==0,"recursive acquire");ck(call(r,c,unlock,n,4)==0x800201c7,"underflow");ck(call(r,c,unlock,n,2)==0,"recursive release");}else ck(call(r,c,trylock,n,1)==0x800201c8,"nonrecursive relock");c.pc+=4;}
void sleep_owner(Runtime&r,AllegrexContext&c){ck(call(r,c,0x9ace131e)==0,"owner sleep");c.pc+=4;}
void exit_owner(Runtime&,AllegrexContext&c){c.pc=sentinel;}
void release_owner(Runtime&r,AllegrexContext&c){ck(call(r,c,unlock,id(r),1)==0,"unlock");c.pc=sentinel;}
void block_wait(Runtime&r,AllegrexContext&c){ck(call(r,c,trylock,id(r),1)==0x800201c4,"try busy");ck(call(r,c,unlock,id(r),1)==0x800201c5,"nonowner unlock");ck(call(r,c,lock,id(r),1,c.gpr[16]?timeout:0)==0,"lock blocks");c.pc+=4;}
void check_acquired(Runtime&r,AllegrexContext&c){ck(c.gpr[2]==0,"wait succeeds");auto&m=r.memory();m.store32(flag,m.load32(flag)*10+c.gpr[16]);ck(call(r,c,unlock,id(r),1)==0,"new owner unlock");c.pc=sentinel;}
void check_timeout(Runtime&r,AllegrexContext&c){ck(c.gpr[2]==0x800201a8&&r.memory().load32(timeout)==0,"timed wait");c.pc=sentinel;}
void check_cancel(Runtime&,AllegrexContext&c){ck(c.gpr[2]==0x800201a9,"cancelled wait");c.pc=sentinel;}
void check_delete(Runtime&,AllegrexContext&c){ck(c.gpr[2]==0x800201b5,"deleted wait");c.pc=sentinel;}
void controller_cancel(Runtime&r,AllegrexContext&c){auto&m=r.memory();inspect(r,c,1,m.load32(tid),1);ck(call(r,c,cancel,id(r),2,num)==0x800201bd,"bad cancel count");ck(call(r,c,cancel,id(r),0,1)==0x800200d3,"bad cancel pointer");inspect(r,c,1,m.load32(tid),1);ck(call(r,c,cancel,id(r),0,num)==0&&m.load32(num)==1,"cancel wait count");inspect(r,c,0,0xffffffff,0);ck(call(r,c,del,id(r))==0,"delete unlocked");ck(call(r,c,trylock,id(r),1)==0x800201c3,"deleted UID");c.pc=sentinel;}
void controller_delete(Runtime&r,AllegrexContext&c){ck(call(r,c,del,id(r))==0,"delete locked");c.pc=sentinel;}
void create_callback(Runtime&r,AllegrexContext&c){auto n=call(r,c,0xe81caf8f,name,other,0);ck(n>0&&n<0x80000000,"callback id");r.memory().store32(cbid,n);c.pc+=4;}
void wait_callback(Runtime&r,AllegrexContext&c){ck(call(r,c,lockcb,id(r),1,0)==0,"callback wait");c.pc+=4;}
void cancel_callback(Runtime&r,AllegrexContext&c){ck(call(r,c,cancel,id(r),0,num)==0&&r.memory().load32(num)==1,"cancel paused wait");c.gpr[2]=0;c.pc=c.gpr[31];}
struct F{Runtime r;std::shared_ptr<VirtualClock> clock=install_system_clock(r);std::shared_ptr<SyncObjects> sync=install_sync_objects(r);std::shared_ptr<Scheduler> s=install_scheduler(r,clock,sync,0x08900000,0x08910000);
 F(){r.set_psp_eabi();r.memory().store8(name,'M');r.memory().store8(name+1,0);r.memory().store32(timeout,1000);}
 unsigned add(unsigned pc,unsigned priority,std::initializer_list<Runtime::RecompiledFunction> funcs,unsigned v=0){auto address=pc;for(auto fn:funcs){r.register_function(address,fn,"mutex fixture");address+=4;}AllegrexContext c{};c.pc=pc;c.gpr[16]=v;c.gpr[29]=sp;c.gpr[31]=sentinel;return s->adopt(c,priority);}
 unsigned start(unsigned attr,bool explicit_unlock=false){auto n=add(owner,16,{make_owner,sleep_owner,explicit_unlock?release_owner:exit_owner},attr);r.memory().store32(tid,n);ck(s->run(2,1)==Scheduler::Result::Budget,"owner sleeping");return n;}
};
}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 {F f;auto o=f.start(0x200,true);auto& m=f.r.memory();auto image=Elf32Image::from_file(argv[1]);ModuleLoader loader(f.r);loader.load("mutex",image,sha256_file(argv[1]),root);module_mutex_fixture::register_generated_functions(f.r);ck(loader.link_imports().installed,"native lock linked");AllegrexContext c{};c.pc=root;c.gpr[4]=id(f.r);c.gpr[5]=1;c.gpr[6]=timeout;c.gpr[29]=sp;c.gpr[31]=sentinel;auto w=f.s->adopt(c,24);bool blocked=false;for(unsigned step=0;step<8&&!blocked;++step){ck(f.s->run(1,1)==Scheduler::Result::Budget,"native waiter running");for(const auto&t:f.s->snapshot_threads())if(t.id==w&&t.state==Scheduler::State::Waiting&&t.wait_kind=="mutex")blocked=true;}ck(blocked,"native waiter blocked");ck(f.s->wake_thread(o)==0,"wake owner");ck(f.s->run(50,1)==Scheduler::Result::Complete&&f.s->context(w)->gpr[2]==0&&m.load32(timeout)>0,"native lock returns after unlock");}
 {F f;auto o=f.start(0);f.r.memory().store32(timeout,20);f.add(waiter,24,{block_wait,check_timeout},1);ck(f.s->run(20,1)==Scheduler::Result::Deadlock,"timeout with sleeping owner");ck(f.s->wake_thread(o)==0,"wake owner");ck(f.s->run(20,1)==Scheduler::Result::Complete,"owner death");}
 {F f;auto o=f.start(0);f.add(waiter,24,{block_wait,check_cancel});f.add(other,32,{controller_cancel});ck(f.s->run(20,1)==Scheduler::Result::Deadlock,"cancel completes waiter");ck(f.s->wake_thread(o)==0,"wake owner");ck(f.s->run(20,1)==Scheduler::Result::Complete,"cancel cleanup");}
 {F f;auto o=f.start(0);f.add(waiter,24,{block_wait,check_delete});f.add(other,32,{controller_delete});ck(f.s->run(20,1)==Scheduler::Result::Deadlock,"delete completes waiter");ck(f.s->wake_thread(o)==0,"wake owner");ck(f.s->run(20,1)==Scheduler::Result::Complete,"delete cleanup");}
 for(auto attr:{0u,0x100u}){F f;auto o=f.start(attr);f.add(waiter,32,{block_wait,check_acquired},1);ck(f.s->run(1,1)==Scheduler::Result::Budget,"first waits");f.add(waiter+0x100,24,{block_wait,check_acquired},2);ck(f.s->run(1,1)==Scheduler::Result::Budget,"second waits");ck(f.s->wake_thread(o)==0,"wake owner to exit");ck(f.s->run(50,1)==Scheduler::Result::Complete,"owner exit hands off");ck(f.r.memory().load32(flag)==(attr?21:12),"FIFO vs priority acquisition order");}
 {F f;auto o=f.start(0);f.r.register_function(other,cancel_callback,"callback");f.add(waiter,24,{create_callback,wait_callback,check_cancel});ck(f.s->run(2,1)==Scheduler::Result::Budget,"callback waiting");ck(f.s->notify_callback(f.r.memory().load32(cbid),7)==0,"notify");ck(f.s->run(20,1)==Scheduler::Result::Deadlock,"callback cancels wait");ck(f.s->wake_thread(o)==0,"wake owner");ck(f.s->run(20,1)==Scheduler::Result::Complete,"callback cleanup");}
 std::cout<<"Eight mutex APIs: real native lock continuation, recursive/nonrecursive, ownership, timeout, cancel, delete, FIFO/priority, owner exit, callback cancellation passed\n";return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
