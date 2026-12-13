#include "psp_nativemaker/io.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace psprecomp;
using namespace psp_nativemaker;
namespace psprecomp::module_callback {void register_generated_functions(Runtime &);}
namespace {
constexpr uint32_t callback=0x08804000,root=0x08805000,mem=0x08808000,fd=mem+16,path=mem+32,out=mem+256,data=mem+512,sp=0x08890000;
void check(bool v,const char *msg){if(!v)throw std::runtime_error(msg);}
uint32_t call(Runtime &r,AllegrexContext &c,uint32_t nid,uint32_t a=0,uint32_t b=0,uint32_t d=0,uint32_t e=0,const char *lib="IoFileMgrForUser"){c.set_gpr(4,a);c.set_gpr(5,b);c.set_gpr(6,d);c.set_gpr(7,e);r.invoke_import(lib,nid,c);return c.gpr[2];}
uint32_t thread(Runtime &r,AllegrexContext &c,uint32_t nid,uint32_t a=0,uint32_t b=0,uint32_t d=0){return call(r,c,nid,a,b,d,0,"ThreadManForUser");}
void set_path(Runtime &r,const std::string &str){auto &m=r.memory();for(size_t i=0;i<=str.size();++i)m.store8(path+i,static_cast<uint8_t>(str.c_str()[i]));}
uint32_t descriptor(Runtime &r){return r.memory().load32(fd);}
void open_async(Runtime &r,AllegrexContext &c){auto &m=r.memory();set_path(r,"disc0:/DATA.bin");auto id=call(r,c,0x89AA9906,path,1,0);check(id==3,"reserved async fd");m.store32(fd,id);m.store32(out,0xdeadbeef);check(call(r,c,0x3251EA56,id,out)==1&&m.load32(out)==0xdeadbeef,"pending poll preserves output");check(call(r,c,0x6A638D83,id,data,1)==0x80020329,"sync read busy");check(call(r,c,0x109F50BC,path,1,0)==4,"reserved fd unavailable to sync open");check(call(r,c,0x810C4BC3,4)==0,"close extra fd");check(call(r,c,0xE23EEC33,id,out)==0,"blocking open wait");c.pc+=4;}
void read_cb(Runtime &r,AllegrexContext &c){auto &m=r.memory();auto id=descriptor(r);check(c.gpr[2]==0&&m.load32(out)==id&&m.load32(out+4)==0,"async open result");m.store8(path,'c');m.store8(path+1,0);auto cb=thread(r,c,0xE81CAF8F,path,callback,mem);check(cb<0x80000000,"create completion callback");check(call(r,c,0xA12A0514,id,cb,0xfeed)==0,"register callback");check(call(r,c,0xB293727F,id,24)==0,"set async priority");check(call(r,c,0xB293727F,id,7)==0x80020193,"invalid priority");m.store32(data,0xaaaaaaaa);check(call(r,c,0xA0B5A7C2,id,data,5)==0,"submit read");check(call(r,c,0xA0B5A7C2,id,data,5)==0x80020329,"duplicate async busy");check(m.load32(data)==0xaaaaaaaa,"no data before deadline");check(call(r,c,0x3251EA56,id,out+1)==0x800200d3,"bad result buffer");check(call(r,c,0x35DBD746,id,out)==0,"callback-aware wait");c.pc+=4;}
void seek(Runtime &r,AllegrexContext &c){auto &m=r.memory();auto id=descriptor(r);check(c.gpr[2]==0&&m.load32(out)==5&&m.load32(out+4)==0&&m.read_c_string(data,6)=="abcde","read result and data");check(m.load32(mem)==1&&m.load32(mem+4)==0xfeed&&m.load32(mem+8)==mem&&c.gpr[16]==0xdeadbeef,"actual generated completion callback and context restoration");check(call(r,c,0xA12A0514,id,0,0)==0,"unregister callback");check(call(r,c,0x3251EA56,id,out)==0x8002032a,"result consumed");m.store32(sp+16,2);check(call(r,c,0x71B19E77,id,0,0xfffffffe,0xffffffff)==0,"signed wide seek");check(call(r,c,0xCB05F8D6,id,0,out)==0,"getasyncstat wait");c.pc+=4;}
void close_async(Runtime &r,AllegrexContext &c){auto &m=r.memory();auto id=descriptor(r);check(c.gpr[2]==0&&m.load32(out)==4&&m.load32(out+4)==0,"seek result");check(call(r,c,0xFF5940B6,id)==0,"close async");check(call(r,c,0x810C4BC3,id)==0x80020329,"close pending busy");check(call(r,c,0xE23EEC33,id,out)==0,"wait close");c.pc+=4;}
void missing_open(Runtime &r,AllegrexContext &c){auto &m=r.memory();check(c.gpr[2]==0&&m.load32(out)==0,"close result");check(call(r,c,0x3251EA56,descriptor(r),out)==0x80010009,"closed fd invalid");set_path(r,"disc0:/does-not-exist");auto id=call(r,c,0x89AA9906,path,1,0);check(id==3,"released fd reusable");check(call(r,c,0xE23EEC33,id,out)==0,"wait failed open");c.pc+=4;}
void write_async(Runtime &r,AllegrexContext &c){auto &m=r.memory();check(c.gpr[2]==0&&m.load32(out)==0x80010002&&m.load32(out+4)==0xffffffff,"sign-extended failed open result");set_path(r,"ms0:/out.bin");auto id=call(r,c,0x109F50BC,path,0x603,0666);check(id==3,"failed open descriptor released");m.store32(fd,id);m.store8(data,'x');m.store8(data+1,'y');check(call(r,c,0x0FACAB19,id,data,2)==0,"async write");check(call(r,c,0xE23EEC33,id,out)==0,"wait write");c.pc+=4;}
void end(Runtime &r,AllegrexContext &c){auto &m=r.memory();check(c.gpr[2]==0&&m.load32(out)==2,"write result");check(call(r,c,0x810C4BC3,descriptor(r))==0,"sync close after consumed write");thread(r,c,0xAA73C935,0);c.pc+=4;}
}
int main(int argc,char **argv){if(argc!=2)return 2;try{
 namespace fs=std::filesystem;auto dir=fs::temp_directory_path()/("nm-async-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));struct Cleanup{fs::path p;~Cleanup(){std::error_code ec;fs::remove_all(p,ec);}} cleanup{dir};fs::create_directories(dir/"disc");fs::create_directories(dir/"save");std::ofstream(dir/"disc"/"Data.BIN")<<"abcdef";
 Runtime rt;auto elf=Elf32Image::from_file(argv[1]);ModuleLoader loader(rt);loader.load("callback",elf,sha256_file(argv[1]));module_callback::register_generated_functions(rt);
 auto clock=install_system_clock(rt);auto sync=install_sync_objects(rt);auto scheduler=install_scheduler(rt,clock,sync,0x08900000,0x08910000);auto io=install_device_io(rt);io->mount("disc0",dir/"disc");io->mount("ms0",dir/"save",true);install_async_device_io(rt,io,scheduler,clock,20);
 auto pc=root;for(auto fn:{open_async,read_cb,seek,close_async,missing_open,write_async,end}){rt.register_function(pc,fn,"async fixture");pc+=4;}AllegrexContext c{};c.pc=root;c.gpr[29]=sp;c.gpr[16]=0xdeadbeef;check(scheduler->adopt(c,32)<0x80000000,"adopt");auto result=scheduler->run(100,1);if(result!=Scheduler::Result::Complete)std::cerr<<"scheduler result "<<static_cast<int>(result)<<" "<<rt.stop_reason()<<'\n';check(result==Scheduler::Result::Complete,"async run completed");std::ifstream f(dir/"save"/"out.bin");std::string content;f>>content;check(content=="xy","actual writable mount async output");check(clock->now()>=120,"guest clock advanced to async deadlines");
 std::cout<<"Async open/read/seek/close/write, signed results, busy/lifetime, generated completion callback and deterministic waits passed\n";return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
