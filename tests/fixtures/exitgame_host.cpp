#include "psp_nativemaker/scheduler.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_exitgame_fixture{void register_generated_functions(Runtime&);}
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned root=0x08804000,host=0x08806000,buf=0x08808000,sp=0x08a20000;
void check(bool b,const char*m){if(!b)throw std::runtime_error(m);}
void setup(Runtime&r,AllegrexContext&c){c.gpr[4]=buf+16;c.gpr[5]=root;c.gpr[6]=buf;r.invoke_import("ThreadManForUser",0xe81caf8f,c);auto id=c.gpr[2];check(id<0x80000000,"create exit callback");c.gpr[4]=id;r.invoke_import("LoadExecForUser",0x4ac57943,c);check(c.gpr[2]==0,"register exit callback");c.pc=host+4;}
void wait(Runtime&r,AllegrexContext&c){r.invoke_import("ThreadManForUser",0x82826f70,c);c.pc=host+8;}
void never(Runtime&r,AllegrexContext&c){r.memory().store32(buf,99);c.pc=0xfffffff0;}
struct F{Runtime r;std::shared_ptr<VirtualClock>clock=install_system_clock(r);std::shared_ptr<SyncObjects>sync=install_sync_objects(r);std::shared_ptr<Scheduler>s=install_scheduler(r,clock,sync,0x08900000,0x08910000);F(const char*p){ModuleLoader l(r);l.load("exitgame",Elf32Image::from_file(p),sha256_file(p),root);module_exitgame_fixture::register_generated_functions(r);check(l.link_imports().installed,"exit import link");}void start(unsigned pc){AllegrexContext c{};c.pc=pc;c.gpr[6]=buf;c.gpr[29]=sp;c.gpr[31]=0xfffffff0;check(s->adopt(c,32)<0x80000000,"adopt");}};
}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 {F f(argv[1]);check(f.s->request_exit_callback()==0x800201a1,"no exit callback");f.start(root);check(f.s->run(20)==Scheduler::Result::Complete&&f.s->exited()&&f.r.stopped()&&f.r.memory().load32(buf)==1,"generated exit stops before next instruction");check(f.s->run(20)==Scheduler::Result::Complete&&f.r.memory().load32(buf)==1,"exit remains final");}
 {F f(argv[1]);f.r.memory().store8(buf+16,'x');f.r.register_function(host,setup,"setup");f.r.register_function(host+4,wait,"wait");f.r.register_function(host+8,never,"never");f.start(host);check(f.s->run(2)==Scheduler::Result::Budget&&!f.s->exited(),"callback thread waits");check(f.s->request_exit_callback()==0,"host queues exit callback");check(f.s->run(20)==Scheduler::Result::Complete&&f.s->exited()&&f.r.memory().load32(buf)==1,"native exit callback ran and stopped guest");check(f.s->request_exit_callback()==0x800201a1,"no request after exit");}
 std::cout<<"Native generated exit game and callback-driven exit tests passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
