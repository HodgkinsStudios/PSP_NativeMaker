#include "psp_nativemaker/network.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_resolver_fixture{void register_generated_functions(Runtime&);}
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned root=0x08804000,out=0x08808000,name=out+32,work=out+512,sp=0x08a20000;
void check(bool b,const char*m){if(!b)throw std::runtime_error(m);}
struct Fixture {Runtime r;std::shared_ptr<VirtualClock>clock=install_system_clock(r);std::shared_ptr<SyncObjects>sync=install_sync_objects(r);std::shared_ptr<Scheduler>s=install_scheduler(r,clock,sync,0x08900000,0x08910000);
 explicit Fixture(ResolverRecords records={}){install_network(r,{}, {},std::move(records));}
 unsigned call(unsigned nid,std::initializer_list<unsigned> args={}){AllegrexContext c{};c.gpr[29]=sp;unsigned n=0;for(auto v:args){if(n<4)c.gpr[4+n]=v;else r.memory().store32(sp+4*n,v);++n;}r.invoke_import("sceNetResolver",nid,c);return c.gpr[2];}
 void text(std::string_view str){for(unsigned i=0;i<str.size();++i)r.memory().store8(name+i,str[i]);r.memory().store8(name+str.size(),0);}
 unsigned create(){check(call(0x244172af,{out,work,256})==0,"create");return r.memory().load32(out);}
 unsigned lookup(unsigned id){return call(0x224c5f44,{id,name,out+8,1,1});}
};}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 Fixture a({{"Example.TEST.",{192,0,2,9}}}),b({{"example.test",{198,51,100,7}}}),disabled;
 check(a.call(0x244172af,{out,work,256})!=0,"init required");check(a.call(0xf3370e61)==0&&b.call(0xf3370e61)==0&&disabled.call(0xf3370e61)==0,"initialize");
 auto id=a.create(),bid=b.create(),did=disabled.create();check(a.call(0x244172af,{out,work,256})==0x80410403,"overlapping scratch");
 a.text("EXAMPLE.test.");b.text("example.test");disabled.text("example.test");check(b.lookup(bid)==0&&b.r.memory().load32(out+8)==0x076433c6,"independent record");check(disabled.lookup(did)==0x80410402,"no implicit DNS");
 auto image=Elf32Image::from_file(argv[1]);ModuleLoader loader(a.r);loader.load("resolver",image,sha256_file(argv[1]),root);module_resolver_fixture::register_generated_functions(a.r);check(loader.link_imports().installed,"link");
 AllegrexContext c{};c.pc=root;c.gpr[4]=id;c.gpr[5]=name;c.gpr[6]=out+8;c.gpr[7]=1;c.gpr[29]=sp;c.gpr[31]=0xfffffff0;a.r.memory().store32(sp+16,1);auto tid=a.s->adopt(c,32);check(a.s->run(30)==Scheduler::Result::Complete&&a.s->context(tid)->gpr[2]==0&&a.r.memory().load32(out+8)==0x090200c0,"native resolver network byte order");
 a.text("192.0.2.55");check(a.lookup(id)==0&&a.r.memory().load32(out+8)==0x370200c0,"numeric IPv4");a.text("absent.test");check(a.lookup(id)==0x80410411&&a.r.memory().load32(out+8)==0x370200c0,"negative lookup leaves output");a.text("-bad.test");check(a.lookup(id)==0x80410414,"invalid label");a.text(std::string(255,'a'));check(a.lookup(id)==0x80410414,"bounded hostname");
 check(a.call(0x224c5f44,{id,name,0,1,1})==0x80410403,"bad pointer");check(a.call(0x94523e09,{id})==0&&a.lookup(id)==0x80410408,"stale UID");auto fresh=a.create();check(fresh!=id,"UID not reused");check(a.call(0x6138194a)==0&&a.call(0xf3370e61)==0&&a.lookup(fresh)==0x80410408,"term clears objects");
 std::cout<<"Native resolver, network byte order, isolated records, negative lookup and lifetime passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
