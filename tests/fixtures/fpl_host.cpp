#include "psp_nativemaker/scheduler.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
using namespace psp_nativemaker; using namespace psprecomp;
namespace psprecomp::module_fpl_fixture{void register_generated_functions(Runtime&);}
namespace {
constexpr unsigned root=0x08804000,owner=0x08805000,worker=0x08806000,control=0x08807000,p=0x08808000,sp=0x08890000,end=0xfffffff0;
constexpr unsigned idp=p,name=p+4,opt=p+40,out=p+48,out2=p+52,to=p+56,buf=p+64,num=p+128,seq=p+132,cbid=p+136;
constexpr unsigned create=0xc07bb470,del=0xed1410e0,alloc=0xd979e9bf,alloccb=0xe7282cb6,tryalloc=0x623ae665,freep=0xf6414a71,cancel=0xa8aa591f,status=0xd8199e4c;
void ck(bool b,const char*m){if(!b)throw std::runtime_error(m);}
unsigned call(Runtime&r,AllegrexContext&c,unsigned n,unsigned a=0,unsigned b=0,unsigned d=0,unsigned e=0,unsigned f=0,unsigned g=0){c.gpr[4]=a;c.gpr[5]=b;c.gpr[6]=d;c.gpr[7]=e;c.gpr[8]=f;c.gpr[9]=g;r.invoke_import("ThreadManForUser",n,c);return c.gpr[2];}
unsigned id(Runtime&r){return r.memory().load32(idp);}
void inspect(Runtime&r,AllegrexContext&c,unsigned free,unsigned waiting,unsigned total=1){auto&m=r.memory();m.store32(buf,56);m.store32(buf+56,0xdeadbeef);ck(call(r,c,status,id(r),buf)==0&&m.load32(buf)==56&&m.load8(buf+4)=='P'&&m.load32(buf+40)==13&&m.load32(buf+44)==total&&m.load32(buf+48)==free&&m.load32(buf+52)==waiting&&m.load32(buf+56)==0xdeadbeef,"status ABI");}
void create_owner(Runtime&r,AllegrexContext&c){auto&m=r.memory();auto attr=c.gpr[16];auto n=call(r,c,create,name,2,attr,13,1,opt);ck(n&&n<0x80000000,"create pool");m.store32(idp,n);ck(call(r,c,0x57cf62dd,n)==6,"UID type");ck(call(r,c,0x94416130,6,num,1,0)==1&&m.load32(num)==n,"UID enumeration");inspect(r,c,1,0);ck(call(r,c,tryalloc,n,out)==0&&(m.load32(out)&63)==0,"aligned allocation");ck(call(r,c,tryalloc,n,out2)==0x80020190&&m.load32(out2)==0,"exhaustion no output");ck(call(r,c,freep,n,m.load32(out)+1)==0x800201b6,"interior free");inspect(r,c,0,0);c.pc+=4;}
void sleep_owner(Runtime&r,AllegrexContext&c){ck(call(r,c,0x9ace131e)==0,"owner sleep");c.pc+=4;}
void free_owner(Runtime&r,AllegrexContext&c){ck(call(r,c,freep,id(r),r.memory().load32(out))==0,"free owner block");c.pc=end;}
void exit_only(Runtime&,AllegrexContext&c){c.pc=end;}
void wait(Runtime&r,AllegrexContext&c){ck(call(r,c,alloc,id(r),out2,c.gpr[16]==9?to:0)==0,"blocking allocate");c.pc+=4;}
void wait_cb(Runtime&r,AllegrexContext&c){ck(call(r,c,alloccb,id(r),out2,0)==0,"callback wait");c.pc+=4;}
void got(Runtime&r,AllegrexContext&c){ck(c.gpr[2]==0&&r.memory().load32(out2)==r.memory().load32(out),"allocated after wake");auto&m=r.memory();m.store32(seq,m.load32(seq)*10+c.gpr[16]);ck(call(r,c,freep,id(r),m.load32(out2))==0,"free allocated block");c.pc=end;}
void timeout(Runtime&r,AllegrexContext&c){ck(c.gpr[2]==0x800201a8&&r.memory().load32(to)==0&&r.memory().load32(out2)==0,"timeout leaves output");c.pc=end;}
void cancelled(Runtime&,AllegrexContext&c){ck(c.gpr[2]==0x800201a9,"cancel wait result");c.pc=end;}
void deleted(Runtime&,AllegrexContext&c){ck(c.gpr[2]==0x800201b5,"delete wait result");c.pc=end;}
void do_cancel(Runtime&r,AllegrexContext&c){inspect(r,c,0,1);ck(call(r,c,cancel,id(r),1)==0x800200d3,"invalid cancel pointer");ck(call(r,c,cancel,id(r),num)==0&&r.memory().load32(num)==1,"cancel count");inspect(r,c,0,0);c.pc=end;}
void do_delete(Runtime&r,AllegrexContext&c){ck(call(r,c,del,id(r))==0,"delete pool");ck(call(r,c,tryalloc,id(r),out)==0x8002019d,"stale UID");c.pc=end;}
void create_cb(Runtime&r,AllegrexContext&c){auto n=call(r,c,0xe81caf8f,name,control,0);ck(n&&n<0x80000000,"callback create");r.memory().store32(cbid,n);c.pc+=4;}
void callback(Runtime&r,AllegrexContext&c){ck(call(r,c,cancel,id(r),num)==0&&r.memory().load32(num)==1,"cancel paused FPL wait");c.gpr[2]=0;c.pc=c.gpr[31];}
void invalid_and_multiple(Runtime&r,AllegrexContext&c){auto&m=r.memory();ck(call(r,c,create,name,2,0,0,1,0)==0x800201b7,"zero block size");ck(call(r,c,create,name,2,0,13,0,0)==0x800201b7,"zero blocks");ck(call(r,c,create,name,2,0,0xffffffffu,2,0)==0x800201b7,"overflow");ck(call(r,c,create,name,1,0,13,2,0)==0x800200d1,"wrong partition");ck(call(r,c,create,name,2,0x8000,13,2,0)==0x80020191,"bad attr");m.store32(opt+4,3);ck(call(r,c,create,name,2,0,13,2,opt)==0x800200d2,"bad alignment");m.store32(opt+4,64);auto n=call(r,c,create,name,2,0x4000,13,2,opt);ck(n&&n<0x80000000,"high pool");m.store32(idp,n);inspect(r,c,2,0,2);ck(call(r,c,tryalloc,n,1)==0x800200d3,"invalid output");ck(call(r,c,tryalloc,n,out)==0&&call(r,c,tryalloc,n,out2)==0,"allocate distinct slots");auto a=m.load32(out),b=m.load32(out2);ck(b-a==64&&a>=0x0890ff00,"stride and high placement");m.store32(a,0x12345678);m.store32(b,0xabcdef01);ck(m.load32(a)==0x12345678&&m.load32(b)==0xabcdef01,"guest backing");ck(call(r,c,freep,n,a)==0&&call(r,c,freep,n,a)==0x800201b6,"double free rejected");ck(call(r,c,tryalloc,n,out)==0&&m.load32(out)==a,"reuse free slot");ck(call(r,c,del,n)==0,"delete populated pool");c.pc=end;}
struct F{Runtime r;std::shared_ptr<Partition> partition=install_user_partition(r,0x08900000,0x08910000);std::shared_ptr<VirtualClock> clock=install_system_clock(r);std::shared_ptr<SyncObjects> sync=install_sync_objects(r);std::shared_ptr<Scheduler>s=install_scheduler(r,clock,sync,partition);F(){r.set_psp_eabi();auto&m=r.memory();m.store8(name,'P');m.store8(name+1,0);m.store32(opt,8);m.store32(opt+4,64);m.store32(to,1000);}
 unsigned add(unsigned pc,unsigned prio,std::initializer_list<Runtime::RecompiledFunction> fs,unsigned arg=0){auto a=pc;for(auto f:fs){r.register_function(a,f,"pool fixture");a+=4;}AllegrexContext c{};c.pc=pc;c.gpr[16]=arg;c.gpr[29]=sp;c.gpr[31]=end;return s->adopt(c,prio);}
 unsigned start(unsigned attr=0,bool release=true){auto n=add(owner,16,{create_owner,sleep_owner,release?free_owner:exit_only},attr);ck(s->run(2,1)==Scheduler::Result::Budget,"owner slept");return n;}
 void wait_until(unsigned w){bool blocked=false;for(unsigned i=0;i<10&&!blocked;++i){ck(s->run(1,1)==Scheduler::Result::Budget,"wait running");for(auto&t:s->snapshot_threads())if(t.id==w&&t.wait_kind=="fpl"&&t.state==Scheduler::State::Waiting)blocked=true;}ck(blocked,"wait actually blocked");}
};}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 {F f;auto before=f.partition->total_free();f.add(owner,16,{invalid_and_multiple});ck(f.s->run(20,1)==Scheduler::Result::Complete&&f.partition->total_free()==before,"partition memory returned");}
 {F f;auto o=f.start();auto image=Elf32Image::from_file(argv[1]);ModuleLoader loader(f.r);loader.load("fpl",image,sha256_file(argv[1]),root);module_fpl_fixture::register_generated_functions(f.r);ck(loader.link_imports().installed,"translated pool import linked");AllegrexContext c{};c.pc=root;c.gpr[4]=id(f.r);c.gpr[5]=out2;c.gpr[6]=to;c.gpr[29]=sp;c.gpr[31]=end;auto w=f.s->adopt(c,24);f.wait_until(w);ck(f.s->wake_thread(o)==0,"wake pool owner");ck(f.s->run(40,1)==Scheduler::Result::Complete&&f.s->context(w)->gpr[2]==0&&f.r.memory().load32(out2)==f.r.memory().load32(out)&&f.r.memory().load32(to)>0,"translated allocation resumes with guest address");}
 {F f;auto o=f.start();f.r.memory().store32(to,10);f.add(worker,24,{wait,timeout},9);ck(f.s->run(40,1)==Scheduler::Result::Deadlock,"timed wait completes");ck(f.s->wake_thread(o)==0&&f.s->run(20,1)==Scheduler::Result::Complete,"timeout cleanup");}
 {F f;auto o=f.start();f.add(worker,24,{wait,cancelled});f.add(control,32,{do_cancel});ck(f.s->run(40,1)==Scheduler::Result::Deadlock,"cancel waiting");ck(f.s->wake_thread(o)==0&&f.s->run(20,1)==Scheduler::Result::Complete,"cancel cleanup");}
 {F f;auto before=f.partition->total_free();auto o=f.start(0,false);f.add(worker,24,{wait,deleted});f.add(control,32,{do_delete});ck(f.s->run(40,1)==Scheduler::Result::Deadlock&&f.partition->total_free()==before,"delete releases backing and wakes");ck(f.s->wake_thread(o)==0&&f.s->run(20,1)==Scheduler::Result::Complete,"delete cleanup");}
 for(auto attr:{0u,0x100u}){F f;auto o=f.start(attr);f.wait_until(f.add(worker,32,{wait,got},1));f.wait_until(f.add(worker+0x100,24,{wait,got},2));ck(f.s->wake_thread(o)==0&&f.s->run(50,1)==Scheduler::Result::Complete,"two waiters");ck(f.r.memory().load32(seq)==(attr?21:12),"FIFO vs priority");}
 {F f;auto o=f.start();f.r.register_function(control,callback,"callback");auto w=f.add(worker,24,{create_cb,wait_cb,cancelled});f.wait_until(w);ck(f.s->notify_callback(f.r.memory().load32(cbid),1)==0,"notify callback");ck(f.s->run(30,1)==Scheduler::Result::Deadlock,"callback cancel");ck(f.s->wake_thread(o)==0&&f.s->run(20,1)==Scheduler::Result::Complete,"callback cleanup");}
 std::cout<<"FPL eight APIs: translated blocking allocation, ABI, bounds, reuse, high alignment, timeout, cancel, delete, priority/FIFO, callback cancellation passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
