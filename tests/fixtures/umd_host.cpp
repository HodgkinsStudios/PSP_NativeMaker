#include "psp_nativemaker/umd.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psp_nativemaker/io.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <fstream>
#include <chrono>
#include <stdexcept>
namespace psprecomp::module_umd_fixture {void register_generated_functions(Runtime &);}
using namespace psprecomp;using namespace psp_nativemaker;
namespace {
constexpr unsigned root=0x08804000,sp=0x08a20000,buf=0x08808000;
void check(bool b,const char *msg){if(!b)throw std::runtime_error(msg);}
struct F {Runtime r;std::shared_ptr<VirtualClock> c=install_system_clock(r);std::shared_ptr<SyncObjects> sy=install_sync_objects(r);std::shared_ptr<Scheduler> s=install_scheduler(r,c,sy,0x08900000,0x08910000);std::shared_ptr<Umd> u;
    F(Umd::Access access={}){u=install_umd(r,c,s,access);const char name[]="disc0:";for(unsigned i=0;i<sizeof(name);++i)r.memory().store8(buf+i,name[i]);}
    unsigned call(unsigned nid,unsigned a=0,unsigned b=0){AllegrexContext x{};x.set_gpr(4,a);x.set_gpr(5,b);r.invoke_import("sceUmdUser",nid,x);return x.gpr[2];}
    unsigned thread(const char *file,unsigned mask,unsigned timeout){auto elf=Elf32Image::from_file(file);ModuleLoader loader(r);loader.load("umd",elf,sha256_file(file),root);module_umd_fixture::register_generated_functions(r);check(loader.link_imports().installed,"native UMD linkage");AllegrexContext x{};x.pc=root;x.set_gpr(4,mask);x.set_gpr(5,timeout);x.set_gpr(29,sp);x.set_gpr(31,0xfffffff0);return s->adopt(x,32);}
};
}
int main(int argc,char **argv){if(argc!=2)return 2;try{
 {F f;check(f.call(0x46ebb729)==0&&f.call(0x6b4a146c)==1,"initial no medium");check(f.call(0xc6183d47,1,buf)==0x80010013,"activate absent");f.u->set_medium(true);check(f.call(0x46ebb729)==1&&f.call(0x6b4a146c)==0x32,"insert readable");check(f.call(0xe83742ba,1,buf)==0&&f.call(0x6b4a146c)==0x12,"deactivation");check(f.call(0xc6183d47,1,buf+1)==0x80010016,"invalid name");check(f.call(0xc6183d47,1,buf)==0&&f.call(0x6b4a146c)==0x32,"activation");f.r.memory().store32(buf+16,8);check(f.call(0x340b7686,buf+16)==0&&f.r.memory().load32(buf+20)==0x10,"disc info ABI");f.u->set_medium(false);check(f.call(0x6b4a146c)==1,"eject");}
 {F f;auto id=f.thread(argv[1],32,1000);f.s->schedule_event(50,[&](Scheduler&){f.u->set_medium(true);});check(f.s->run(40,4)==Scheduler::Result::Complete&&f.s->context(id)->gpr[2]==0&&f.c->now()>=50&&f.c->now()<1000,"native wait wakes on insertion, no stale timeout");}
 {F f;auto id=f.thread(argv[1],32,50);check(f.s->run(40,4)==Scheduler::Result::Complete&&f.s->context(id)->gpr[2]==0x800201a8&&f.c->now()>=50,"native timed wait");}
 {F f;auto id=f.thread(argv[1],32,1000);f.s->schedule_event(25,[&](Scheduler&){check(f.call(0x6af9b50a)==0,"cancel wait");});check(f.s->run(40,4)==Scheduler::Result::Complete&&f.s->context(id)->gpr[2]==0x800201a9&&f.c->now()<1000,"native cancelled wait");}
#ifdef PSP_NATIVEMAKER_POSIX_IO
 {F f;auto io=install_device_io(f.r);namespace fs=std::filesystem;auto path=fs::temp_directory_path()/ ("nm-umd-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));fs::create_directory(path);struct Cleanup{fs::path p;~Cleanup(){std::error_code e;fs::remove_all(p,e);}} cleanup{path};std::ofstream(path/"data")<<"hello";io->mount("disc0",path);f.u=install_umd(f.r,f.c,f.s,[io](bool active){io->set_available("disc0",active);});check(io->open("disc0:/data",1,0)==0x80010013,"absent mount gate");f.u->set_medium(true);auto fd=io->open("disc0:/data",1,0),dir=io->dopen("disc0:/");check(fd==3&&dir<0x80000000,"mounted medium");check(io->read(f.r.memory(),fd,buf+64,2)==2&&f.r.memory().load8(buf+64)=='h',"actual media data");f.u->set_medium(false);check(io->read(f.r.memory(),fd,buf+64,1)==0x80010013&&io->dread(f.r.memory(),dir,buf+128)==0x80010013,"eject invalidates files and directories");f.u->set_medium(true);check(io->read(f.r.memory(),fd,buf+64,1)==0x80010013,"reinsert does not revive old descriptor");check(io->close(fd)==0&&io->dclose(dir)==0,"stale descriptors closable");fd=io->open("disc0:/data",1,0);check(fd==3&&io->read(f.r.memory(),fd,buf+64,5)==5,"new open on reinsert");}
#endif
 std::cout<<"UMD medium state, mounted data gate, native status wait, deadline and cancellation passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
