#include "psp_nativemaker/network.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_network_fixture{void register_generated_functions(Runtime&);}
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned root=0x08804000,local=0x08808000,remote=local+16,data=local+32,port=local+128,len=local+132,statbuf=local+160,sp=0x08a20000;
constexpr MacAddress a{2,0,0,0,0,1},b{2,0,0,0,0,2},broadcast{255,255,255,255,255,255};
void check(bool b,const char*m){if(!b)throw std::runtime_error(m);}
struct F{Runtime r;std::shared_ptr<VirtualClock> clock=install_system_clock(r);std::shared_ptr<SyncObjects>sy=install_sync_objects(r);std::shared_ptr<Scheduler>s=install_scheduler(r,clock,sy,0x08900000,0x08910000);
 F(std::shared_ptr<LocalAdhocBus> bus,MacAddress mac){install_network(r,std::move(bus),mac);r.memory().copy_in(local,mac);}
 unsigned call(const char*lib,unsigned nid,std::initializer_list<unsigned> args={}){AllegrexContext c{};c.gpr[29]=sp;unsigned n=0;for(auto v:args){if(n<4)c.gpr[4+n]=v;else r.memory().store32(sp+4*n,v);++n;}r.invoke_import(lib,nid,c);return c.gpr[2];}
 unsigned core(unsigned nid,std::initializer_list<unsigned> args={}){return call("sceNet",nid,args);}
 unsigned adh(unsigned nid,std::initializer_list<unsigned> args={}){return call("sceNetAdhoc",nid,args);}
 void init(){check(core(0x39af39a6,{4096,32,1024,32,1024})==0&&adh(0xe1d621d7)==0,"network init");}
 unsigned create(unsigned p,unsigned cap=16){return adh(0x6f92741b,{local,p,cap,0});}
 unsigned send(unsigned id,unsigned p,unsigned n=4){return adh(0xabed3790,{id,remote,p,data,n,0,1});}
 unsigned recv(unsigned id,unsigned capacity=16,unsigned flags=1){r.memory().store32(len,capacity);return adh(0xdfe53e03,{id,remote,port,data,len,0,flags});}
};}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 auto bus=make_local_adhoc_bus();F x(bus,a),y(bus,b),disabled({},a),duplicate(bus,a),isolated(make_local_adhoc_bus(),b);check(disabled.core(0x39af39a6,{4096,32,1024,32,1024})==0x80000004,"no automatic network");check(x.adh(0xe1d621d7)==0x80410712,"core required");x.init();y.init();isolated.init();check(duplicate.core(0x39af39a6,{4096,32,1024,32,1024})==0x80410702,"unique MAC");check(x.core(0x0bf0a3ae,{remote})==0&&x.core(0x89360950,{remote,data})==0,"MAC formatting");std::array<std::uint8_t,18> str{};x.r.memory().copy_out(data,str);check(std::string(reinterpret_cast<char*>(str.data()))=="02:00:00:00:00:01","exact MAC");
 // WLAN identity is valid before NetInit, and disabled transport remains disabled.
 {F offline({},a),online(bus,b);auto &m=offline.r.memory();check(offline.call("sceWlanDrv",0xd7763699)==0&&online.call("sceWlanDrv",0xd7763699)==1,"WLAN switch reflects transport");check(offline.call("sceWlanDrv",0x0c622081,{remote})==0,"offline WLAN identity");MacAddress mac{};m.copy_out(remote,mac);check(mac==a,"virtual MAC not host MAC");check(offline.call("sceWlanDrv",0x0c622081,{0})==0x800200d3,"WLAN invalid pointer");
 const std::array<std::uint8_t,18> text{'a','B',':','0','1',':','2','3',':','4','5',':','6','7',':','8','9',0};m.copy_in(data,text);check(offline.core(0xd27961c9,{data,remote})==0,"void MAC parse");m.copy_out(remote,mac);check(mac==MacAddress{0xab,1,0x23,0x45,0x67,0x89},"mixed-case MAC parse");m.store8(data,'Z');offline.core(0xd27961c9,{data,remote});MacAddress after{};m.copy_out(remote,after);check(after==mac,"invalid MAC leaves destination intact");}
 auto image=Elf32Image::from_file(argv[1]);ModuleLoader l(x.r);l.load("network",image,sha256_file(argv[1]),root);module_network_fixture::register_generated_functions(x.r);check(l.link_imports().installed,"native linkage");AllegrexContext c{};c.pc=root;c.gpr[4]=local;c.gpr[5]=1200;c.gpr[6]=16;c.gpr[29]=sp;c.gpr[31]=0xfffffff0;auto tid=x.s->adopt(c,32);check(x.s->run(30)==Scheduler::Result::Complete,"native create");auto id=x.s->context(tid)->gpr[2];check(id==1,"native socket id");auto dst=y.create(1200),iso=isolated.create(1200);check(dst==1&&iso==1&&x.create(1200)==0x8041070a,"duplicate ports");check(x.create(1234,4096)==0x80400706,"pool budget");check(y.recv(dst)==0x80410709&&y.recv(dst,16,0)==0x80000004,"empty receive/nonblocking only");
 x.r.memory().copy_in(remote,b);x.r.memory().store32(data,0x04030201);check(x.send(id,1200)==0&&x.send(id,1200)==0,"real packets");check(isolated.recv(iso)==0x80410709,"bus isolation");check(y.adh(0xc7c1fc57,{len,0})==0&&y.r.memory().load32(len)==20,"query stat size");check(y.adh(0xc7c1fc57,{len,statbuf})==0&&y.r.memory().load32(statbuf+16)==8&&y.r.memory().load16(statbuf+14)==1200,"queued byte stats");check(y.recv(dst,2)==0x80400706&&y.r.memory().load32(len)==4,"too short retains packet");check(y.recv(dst)==0&&y.r.memory().load32(data)==0x04030201&&y.r.memory().load16(port)==1200&&y.r.memory().load32(len)==4,"real received payload");MacAddress src{};y.r.memory().copy_out(remote,src);check(src==a,"source address");check(y.recv(dst)==0&&y.recv(dst)==0x80410709,"FIFO consumed");x.r.memory().copy_in(remote,broadcast);for(unsigned i=0;i<4;++i)check(x.send(id,1200)==0,"broadcast");check(x.send(id,1200)==0x80410709&&x.recv(id)==0x80410709,"backpressure and no self broadcast");check(y.recv(dst)==0,"drain");check(x.send(id,1200)==0,"capacity recovered");check(y.adh(0x7f27bb5e,{dst,0})==0&&y.recv(dst)==0x80410701&&x.send(id,1200)==0x8041070b,"deletion invalidates routes");check(y.create(1200)==1&&y.recv(1)==0x80410709,"no stale packets on reuse");check(x.core(0x281928a9)==0x80410714&&x.adh(0xa62c6f57)==0&&x.core(0x281928a9)==0,"lifecycle");duplicate.init();
 std::cout<<"Native PDP create, isolated multi-runtime packet transport, FIFO, broadcast, backpressure, stats and lifecycle passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
