#include "psp_nativemaker/network.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_adhocctl_fixture{void register_generated_functions(Runtime&);}
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned root=0x08804000,handler=root+0x24,local=0x08808000,remote=local+16,data=local+32,port=local+128,len=local+132,product=local+192,group=local+224,events=local+256,events2=local+272,sp=0x08a20000,shim=0x08830000;
constexpr MacAddress a{2,0,0,0,0,1},b{2,0,0,0,0,2},c{2,0,0,0,0,3};
void check(bool b,const char*m){if(!b)throw std::runtime_error(m);}
struct F{Runtime r;std::shared_ptr<VirtualClock> clock=install_system_clock(r);std::shared_ptr<SyncObjects>sy=install_sync_objects(r);std::shared_ptr<Scheduler>s=install_scheduler(r,clock,sy,0x08900000,0x08910000);
 F(std::shared_ptr<LocalAdhocBus> bus,MacAddress mac){install_network(r,std::move(bus),mac,{},s);r.memory().copy_in(local,mac);}
 unsigned call(const char*lib,unsigned nid,std::initializer_list<unsigned> args={}){AllegrexContext c{};c.gpr[29]=sp;unsigned n=0;for(auto v:args){if(n<4)c.gpr[4+n]=v;else r.memory().store32(sp+4*n,v);++n;}r.invoke_import(lib,nid,c);return c.gpr[2];}
 unsigned core(unsigned nid,std::initializer_list<unsigned> a={}){return call("sceNet",nid,a);} unsigned adh(unsigned nid,std::initializer_list<unsigned> a={}){return call("sceNetAdhoc",nid,a);} unsigned ctl(unsigned nid,std::initializer_list<unsigned> a={}){return call("sceNetAdhocctl",nid,a);}
 void text(unsigned addr,std::string_view v){for(unsigned i=0;i<v.size();++i)r.memory().store8(addr+i,v[i]);r.memory().store8(addr+v.size(),0);}
 void init(std::string_view prod="TEST00001"){check(core(0x39af39a6,{4096,32,1024,32,1024})==0&&adh(0xe1d621d7)==0,"network init");r.memory().store32(product,0);text(product+4,prod);check(ctl(0xe26f226e,{1024,32,product})==0,"control init");}
 unsigned create(){return adh(0x6f92741b,{local,1200,32,0});}
 unsigned send(unsigned id,const MacAddress& dest){r.memory().copy_in(remote,dest);r.memory().store32(data,0x12345678);return adh(0xabed3790,{id,remote,1200,data,4,0,1});}
 unsigned recv(unsigned id){r.memory().store32(len,16);return adh(0xdfe53e03,{id,remote,port,data,len,0,1});}
 unsigned connect(std::string_view name){text(group,name);return ctl(0x0ad043ed,{group});}
 unsigned run(unsigned entry,unsigned arg=0){AllegrexContext x{};x.pc=entry;x.gpr[4]=arg;x.gpr[29]=sp;x.gpr[31]=0xfffffff0;x.gpr[16]=0x12345678;auto tid=s->adopt(x,32);check(s->run(100,4)==Scheduler::Result::Complete,"native scheduled control call");auto result=s->context(tid);check(result&&result->gpr[16]==0x12345678,"caller preserved");return result->gpr[2];}
};}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 auto bus=make_local_adhoc_bus();F x(bus,a),y(bus,b),z(bus,c);check(x.ctl(0x0ad043ed,{group})==0x80410b08,"requires ctl init");x.init();y.init();z.init("TEST00002");auto xid=x.create(),yid=y.create(),zid=z.create();check(xid==1&&yid==1&&zid==1,"endpoints");check(x.send(xid,b)==0x8041070b,"not connected");check(y.connect("ROOM2")==0&&z.connect("ROOM1")==0,"independent groups/products");
 auto image=Elf32Image::from_file(argv[1]);ModuleLoader loader(x.r);loader.load("adhocctl",image,sha256_file(argv[1]),root);module_adhocctl_fixture::register_generated_functions(x.r);check(loader.link_imports().installed&&x.r.has_function(handler),"generated handler seed");
 check(x.ctl(0x20b317a0,{0,events})==0x80410b04,"invalid handler");auto h1=x.ctl(0x20b317a0,{handler,events}),h2=x.ctl(0x20b317a0,{handler,events2});check(h1<0x80000000&&h2>h1&&h2<0x80000000,"handler registration");x.text(group,"ROOM1");check(x.ctl(0x0ad043ed,{group})==0x80000004,"host cannot skip native handlers");check(x.run(root,group)==0,"generated connect");for(auto p:{events,events2})check(x.r.memory().load32(p)==1&&x.r.memory().load32(p+4)==0&&x.r.memory().load32(p+8)==1,"actual native connect event");check(x.send(xid,b)==0x8041070b&&x.send(xid,c)==0x8041070b,"group and product isolation");
 check(y.ctl(0x34401d65)==0&&y.connect("ROOM1")==0&&x.send(xid,b)==0&&y.recv(yid)==0&&y.r.memory().load32(data)==0x12345678,"same-group packet");check(x.send(xid,b)==0&&y.ctl(0x34401d65)==0&&y.connect("ROOM1")==0&&y.recv(yid)==0x80410709,"membership change discards stale queue");check(x.send(xid,b)==0,"queued packet");check(x.ctl(0x6402490b,{h2})==0&&x.ctl(0x6402490b,{h2})==0x80410b06,"handler deletion");
 x.r.register_function(shim,[](Runtime&r,AllegrexContext&c){r.invoke_import("sceNetAdhocctl",0x34401d65,c);c.pc=0xfffffff0;},"test disconnect import");check(x.run(shim)==0&&x.r.memory().load32(events)==2&&x.r.memory().load32(events+8)==2&&x.r.memory().load32(events2+8)==1,"native disconnect handler only live registration");check(y.recv(yid)==0x80410709&&x.send(xid,b)==0x8041070b,"disconnect purges routes");check(x.ctl(0x9d689e13)==0&&x.adh(0xa62c6f57)==0&&x.core(0x281928a9)==0,"ordered cleanup");
 {F replaced(bus,a);replaced.init();auto id=replaced.create();check(replaced.connect("ROOM1")==0&&replaced.send(id,b)==0,"rejoin after termination");}check(y.recv(yid)==0x80410709,"destruction purges old membership packets");
 std::cout<<"Adhocctl native connect/disconnect handlers, product/group isolation, stale queue purge and lifecycle passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
