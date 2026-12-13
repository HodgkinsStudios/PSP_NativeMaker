#include "psp_nativemaker/apctl.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_apctl_fixture {void register_generated_functions(Runtime&);}
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned root=0x08804000,handler=root+0x50,base=0x08808000,events=base+256,events2=base+512,sp=0x08a20000,shim=0x08830000;
constexpr unsigned init=0xe2f91f9b,term=0xb3edd0ec,connect=0xcfb957c6,disconnect=0x24fe91a1,state=0x5deac81b,info=0x2befdf23,add=0x8abadd51,del=0x5963991b;
void check(bool b,const char*m){if(!b)throw std::runtime_error(m);}
struct F {Runtime r;std::shared_ptr<VirtualClock> clock=install_system_clock(r);std::shared_ptr<SyncObjects> sync=install_sync_objects(r);std::shared_ptr<Scheduler>s=install_scheduler(r,clock,sync,0x08900000,0x08910000);
 F(std::optional<VirtualAccessPoint> p){install_apctl(r,s,std::move(p));}
 unsigned call(unsigned nid,std::initializer_list<unsigned> args={}){AllegrexContext q{};q.gpr[29]=sp;unsigned n=0;for(auto a:args)q.gpr[4+n++]=a;r.invoke_import("sceNetApctl",nid,q);return q.gpr[2];}
 unsigned run(unsigned entry,unsigned arg=0){AllegrexContext q{};q.pc=entry;q.gpr[4]=arg;q.gpr[29]=sp;q.gpr[31]=0xfffffff0;q.gpr[16]=0xabcdef12;auto t=s->adopt(q,32);check(s->run(1000,4)==Scheduler::Result::Complete,"native callback sequence");auto c=s->context(t);check(c&&c->gpr[16]==0xabcdef12&&c->gpr[29]==sp,"caller context");return c->gpr[2];}
 unsigned getstate(){check(call(state,{base})==0,"state query");return r.memory().load32(base);}
 std::string text(unsigned p,unsigned max){std::string v;for(unsigned i=0;i<max;++i){auto c=r.memory().load8(p+i);if(!c)break;v+=char(c);}return v;}
 void record(unsigned p,unsigned index,unsigned from,unsigned to,unsigned event){check(r.memory().load32(p+4+index*16)==from&&r.memory().load32(p+8+index*16)==to&&r.memory().load32(p+12+index*16)==event&&r.memory().load32(p+16+index*16)==0,"five-arg native event log");}
};}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 VirtualAccessPoint profile{7,"Local test profile","NATIVE-LOCAL",{2,1,2,3,4,5},{192,0,2,7},{255,255,255,0},{},{}, {},6,83};F x(profile),y(profile),disabled({});
 check(x.call(init,{1024,32})==0&&y.call(init,{1024,32})==0&&disabled.call(init,{1024,32})==0,"init");check(disabled.call(connect,{7})==0x80410a06&&disabled.getstate()==0,"no implicit connection");check(x.call(connect,{8})==0x80410a09&&x.getstate()==0,"invalid profile");check(x.call(info,{8,base})==0x80410a05,"disconnected info");
 auto img=Elf32Image::from_file(argv[1]);ModuleLoader loader(x.r);loader.load("apctl",img,sha256_file(argv[1]),root);module_apctl_fixture::register_generated_functions(x.r);check(loader.link_imports().installed&&x.r.has_function(handler),"native handler linked");
 auto h1=x.call(add,{handler,events}),h2=x.call(add,{handler,events2});check(h1<0x80000000&&h2>h1&&h2<0x80000000,"handler registrations");check(x.call(connect,{7})==0x80000004&&x.getstate()==0,"host cannot skip guest handlers");check(x.run(root,7)==0&&x.getstate()==4&&y.getstate()==0,"native connect sequence and isolation");
 for(auto p:{events,events2}){check(x.r.memory().load32(p)==3,"three events");x.record(p,0,0,2,0);x.record(p,1,2,3,3);x.record(p,2,3,4,4);}
 check(x.call(info,{8,base})==0&&x.text(base,16)=="192.0.2.7","configured IP");check(x.call(info,{2,base})==0&&x.text(base,32)=="NATIVE-LOCAL","configured SSID");check(x.call(info,{5,base})==0&&x.r.memory().load8(base)==83,"configured strength");check(x.call(info,{1,base})==0&&x.r.memory().load8(base+5)==5,"configured BSSID");check(x.call(info,{99,base})==0x80410a02&&x.call(info,{8,0})==0x80410a02,"invalid field or pointer");
 check(x.call(term)==0x80410a04&&x.call(del,{h2})==0,"term requires disconnect and delete handler");x.r.register_function(shim,[](Runtime&r,AllegrexContext&c){r.invoke_import("sceNetApctl",disconnect,c);c.pc=0xfffffff0;},"test disconnect import");check(x.run(shim)==0&&x.getstate()==0,"native disconnect");check(x.r.memory().load32(events)==4&&x.r.memory().load32(events2)==3,"only live handler called");x.record(events,3,4,0,5);check(x.call(term)==0&&x.call(init,{1024,32})==0&&x.call(connect,{7})==0,"clean reinit");
 std::cout<<"Virtual AP profile, native five-argument callbacks, state and info queries, isolation and lifecycle passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
