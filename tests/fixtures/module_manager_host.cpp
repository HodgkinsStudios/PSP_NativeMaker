#include "psp_nativemaker/module_manager.hpp"
#include "psp_nativemaker/io.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_managed_fixture{void register_generated_functions(Runtime&);}
using namespace psprecomp;using namespace psp_nativemaker;
namespace {
constexpr unsigned base=0x08904000,host=0x08804000,buf=0x08808000,path=buf+0x100,status=buf+4,sp=0x08a20000;
constexpr unsigned unknown=0x8002012e,busy=0x80020143,unsupported=0x80000004,bad_arg=0x800200d2;
void check(bool b,const char*m){if(!b)throw std::runtime_error(m);}
unsigned call(Runtime&r,AllegrexContext&c,unsigned nid,unsigned a=0,unsigned b=0,unsigned d=0,unsigned e=0,unsigned opt=0){c.gpr[4]=a;c.gpr[5]=b;c.gpr[6]=d;c.gpr[7]=e;r.memory().store32(c.gpr[29]+16,opt);r.invoke_import("ModuleMgrForUser",nid,c);c.pc+=4;return c.gpr[2];}
void load(Runtime&r,AllegrexContext&c){check(!r.has_function(base),"catalog inactive before load");check(call(r,c,0xd8b73127,base)==unknown,"inactive catalog has no owner");c.pc-=4;check(call(r,c,0x977de386,path,1)==unsupported,"unsupported flags");c.pc-=4;auto uid=call(r,c,0x977de386,path);check(uid<0x80000000&&r.has_function(base)&&r.memory().load32(base)!=0,"actual native image loaded");check(call(r,c,0xd8b73127,base)==uid,"loaded code UID");c.pc-=4;check(call(r,c,0xd8b73127,base+0x1000)==uid,"loaded data UID");c.pc-=4;check(call(r,c,0xd8b73127,base+0x500)==unknown,"gap is not a loaded segment");c.pc-=4;c.gpr[16]=uid;}
void start(Runtime&r,AllegrexContext&c){auto uid=c.gpr[16];check(call(r,c,0x50f0c1ec,uid,4,0,status)==0x800200d3,"bad args rejected");c.pc-=4;check(call(r,c,0x977de386,path)==busy,"duplicate load rejected");c.pc-=4;check(call(r,c,0x50f0c1ec,uid,4,buf,status)==0,"scheduled start");}
void started(Runtime&r,AllegrexContext&c){check(c.gpr[2]==c.gpr[16]&&r.memory().load32(buf)==0x1111&&r.memory().load32(status)==0,"real native start and return status");check(call(r,c,0x2e0911aa,c.gpr[16])==busy,"started unload rejected");c.pc-=4;check(call(r,c,0xd1ff982a,c.gpr[16],4,buf,status)==0,"scheduled stop");}
void stopped(Runtime&r,AllegrexContext&c){check(c.gpr[2]==c.gpr[16]&&r.memory().load32(buf)==0x2222&&r.memory().load32(status)==0,"real native stop and status");auto uid=c.gpr[16];check(call(r,c,0x2e0911aa,uid)==uid&&!r.has_function(base)&&!r.has_function(base|0x40000000)&&r.memory().load32(base)==0&&r.memory().load32(base+0x1000)==0,"unload zero and deactivate");c.pc-=4;check(call(r,c,0xd8b73127,base)==unknown,"unloaded address no owner");c.pc-=4;check(call(r,c,0x2e0911aa,uid)==unknown,"stale UID");c.pc-=4;auto next=call(r,c,0x977de386,path);check(next!=uid&&next<0x80000000&&r.has_function(base),"fresh module reload");check(call(r,c,0xd8b73127,base)==next,"reload publishes fresh UID");c.pc-=4;c.gpr[16]=next;}
void final_unload(Runtime&r,AllegrexContext&c){check(call(r,c,0x2e0911aa,c.gpr[16])==c.gpr[16]&&!r.has_function(base),"unload never-started module");c.pc=0xfffffff0;}
void ownership_fixture(const Elf32Image &image){
 Runtime r;auto clock=install_system_clock(r);auto sync=install_sync_objects(r);auto s=install_scheduler(r,clock,sync,0x08a00000,0x08a10000);auto loader=std::make_shared<ModuleLoader>(r);
 auto hash=sha256_bytes(image.bytes().data(),image.bytes().size());auto first=loader->load("first",image,hash,host);auto second=loader->load("second",image,hash,base);
 check(first.uid && second.uid && first.uid!=second.uid,"unique loaded module IDs");
 auto manager=install_module_manager(r,s,loader);loader->reserve(0x08b00000,0x08b01000);
 for(const auto &m:loader->modules())for(auto span:m.ranges){check(loader->module_uid_by_address(span.begin)==m.uid && loader->module_uid_by_address(span.end-1)==m.uid,"inclusive start/exclusive end");check(loader->module_uid_by_address(span.end)==0,"end outside segment");}
 check(!loader->module_uid_by_address(0)&&!loader->module_uid_by_address(0x08b00000)&&!loader->module_uid_by_address(host+0x500),"invalid, reservation and gap unowned");
 r.memory().store32(buf,first.uid);r.memory().store32(buf+4,second.uid);r.memory().store32(buf+8,0);r.memory().store8(path,'t');r.memory().store8(path+1,0);
 r.register_function(host,[](Runtime&r,AllegrexContext&c){check(call(r,c,0xf0a26395)==r.memory().load32(buf),"adopted thread owner");c.pc-=4;check(call(r,c,0xd8b73127,base)==r.memory().load32(buf+4),"second module lookup");c.pc-=4;c.gpr[4]=path;c.gpr[5]=base;c.gpr[6]=24;c.gpr[7]=4096;c.gpr[8]=0x80000000;c.gpr[9]=0;r.memory().store32(c.gpr[29]+16,0x80000000);r.memory().store32(c.gpr[29]+20,0);r.invoke_import("ThreadManForUser",0x446d8de6,c);check(c.gpr[2]<0x80000000,"child thread created");c.gpr[16]=c.gpr[2];c.pc=host+4;},"owner-create");
 r.register_function(host+4,[](Runtime&r,AllegrexContext&c){c.gpr[4]=c.gpr[16];c.gpr[5]=0;c.gpr[6]=0;r.invoke_import("ThreadManForUser",0xf475845d,c);check(c.gpr[2]==0,"child started");c.pc=0xfffffff0;},"owner-start");
 r.register_function(base,[](Runtime&r,AllegrexContext&c){check(call(r,c,0xf0a26395)==r.memory().load32(buf),"child inherits creator module despite foreign entry");r.memory().store32(buf+8,1);c.pc=0xfffffff0;},"owner-child");
 AllegrexContext c{};c.pc=host;c.gpr[29]=sp;c.gpr[31]=0xfffffff0;check(s->adopt(c,32)<0x80000000,"owner adopt");check(s->run(100,4)==Scheduler::Result::Complete && r.memory().load32(buf+8)==1,"owner fixture complete");
}
void mismatch(Runtime&r,AllegrexContext&c){check(call(r,c,0x977de386,path)==bad_arg&&!r.has_function(base)&&r.memory().load32(base)==0,"tampered file rejected without mapping");c.pc=0xfffffff0;}
}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 Runtime r;auto clock=install_system_clock(r);auto sync=install_sync_objects(r);auto s=install_scheduler(r,clock,sync,0x08a00000,0x08a10000);auto loader=std::make_shared<ModuleLoader>(r);auto image=Elf32Image::from_file(argv[1]);ownership_fixture(image);auto bytes=image.bytes();bool tamper=true;
#ifdef PSP_NATIVEMAKER_POSIX_IO
 auto io=install_device_io(r);io->mount("ms0",std::filesystem::path(argv[1]).parent_path());check(io->read_file("ms0:/module.prx")==bytes,"mount-confined real PRX read");check(!io->read_file("ms0:/../module.prx")&&!io->read_file("ms0:/module.prx",1),"mount and size rejection");
 auto source=[&](std::string_view p)->std::optional<std::vector<std::uint8_t>>{auto b=io->read_file(p);if(b&&tamper)(*b)[0]^=1;return b;};
#else
 auto source=[&](std::string_view p)->std::optional<std::vector<std::uint8_t>>{if(p!="ms0:/module.prx")return {};auto b=bytes;if(tamper)b[0]^=1;return b;};
#endif
 auto manager=install_module_manager(r,s,loader,source);module_managed_fixture::register_generated_functions(r);manager->approve("ms0:/module.prx",image,sha256_file(argv[1]),base);check(!r.has_function(base),"inactive catalog code");bool overlap=false;try{loader->reserve(base,base+4);}catch(const std::exception&){overlap=true;}check(overlap,"inactive catalog RAM reservation");check(!r.has_hle("ModuleMgrForUser",0xd675ebb8),"self-unload remains unbound");
 const std::string name="ms0:/module.prx";for(unsigned i=0;i<=name.size();++i)r.memory().store8(path+i,name.c_str()[i]);
 r.register_function(host+0x100,mismatch,"mismatch");AllegrexContext c{};c.pc=host+0x100;c.gpr[29]=sp;c.gpr[31]=0xfffffff0;s->adopt(c,32);check(s->run(30)==Scheduler::Result::Complete,"tamper test complete");tamper=false;
 r.register_function(host,load,"load");r.register_function(host+4,start,"start");r.register_function(host+8,started,"started");r.register_function(host+12,stopped,"stopped");r.register_function(host+16,final_unload,"unload");c.pc=host;check(s->adopt(c,32)<0x80000000,"caller adopt");check(s->run(100,4)==Scheduler::Result::Complete,"full lifecycle complete");check(loader->modules().empty()&&clock->now()>=5,"loader and delay state");c.pc=base;check(s->adopt(c,32)==bad_arg,"inactive code cannot be adopted");
 std::cout<<"Hash-checked real PRX load, blocking native start, stop, unload, reload, stale UID and inactive AOT gate passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
