#include "psp_nativemaker/ge.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_ge_fixture {void register_generated_functions(Runtime &);}
using namespace psprecomp;using namespace psp_nativemaker;
namespace {
constexpr std::uint32_t root=0x08804000,list=0x08808000,sub=list+0x100,sp=0x08a20000;
void check(bool v,const char *what){if(!v)throw std::runtime_error(what);}
struct F{Runtime r;std::shared_ptr<VirtualClock> c=install_system_clock(r);std::shared_ptr<SyncObjects> sy=install_sync_objects(r);std::shared_ptr<Scheduler>s=install_scheduler(r,c,sy,0x08900000,0x08910000);std::shared_ptr<Ge>g=install_ge(r,c,s);
std::uint32_t h(std::uint32_t nid,std::uint32_t a=0,std::uint32_t b=0,std::uint32_t d=0,std::uint32_t e=0){AllegrexContext x{};x.set_gpr(4,a);x.set_gpr(5,b);x.set_gpr(6,d);x.set_gpr(7,e);r.invoke_import("sceGe_user",nid,x);return x.gpr[2];}
void words(std::uint32_t a,std::initializer_list<std::uint32_t>w){for(auto x:w){r.memory().store32(a,x);a+=4;}}
std::uint32_t en(std::uint32_t a,std::uint32_t b=0){return h(0xAB49E76A,a,b,0xffffffff);}
std::uint32_t poll(std::uint32_t i){return h(0x03444EB4,i,1);}
};
}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 {F f;check(f.h(0xE47E40E4)==0x04000000&&f.h(0x1F6752AD)==2097152,"EDRAM");
  f.words(list,{0x10080000,0x0a808100,0x01809000,0x08808014,0x04000001,0x0f000000,0x0c000000});
  f.words(sub,{0x13000001,0x12000100,0x0b000000});
  f.words(list+0x200,{0x9c000123,0x0f000000,0x0c000000});
  auto i=f.en(list,list+8),j=f.en(list+0x200);check(i<0x80000000&&j!=i&&f.poll(i)==1&&f.poll(j)==1,"queue");
  check(f.s->run(16,1)==Scheduler::Result::Complete&&f.poll(i)==3&&f.poll(j)==1,"stall after CALL/RET");check(f.g->registers().offset==0&&f.h(0xDC93CFEF,0x12)==0x12000100,"register state and offset restoration");
  check(f.h(0xB448EC0D)==i&&f.poll(i)==4,"pause");check(f.h(0xE0D68148,i,0)==0&&f.h(0x4C06E472)==0,"resume");check(f.s->run(16,1)==Scheduler::Result::Complete&&f.poll(i)==0&&f.poll(j)==0&&f.h(0xB287BD61,1)==0,"list completion");check(f.g->registers().vertex==0x08809000&&f.h(0xDC93CFEF,0x9c)==0x9c000123,"real register writes and jump");
  check(f.en(list+1)==0x80000103&&f.h(0xAB49E76A,list,0,1)==0x80000100,"invalid and unsupported parameters");
 }
 {F f;auto &m=f.r.memory();constexpr auto args=list+0x400,stack=list+0x800;
  f.words(list,{0x10080000,0x0a808100,0x0f000000,0x0c000000});
  f.words(sub,{0x0b000000});
  f.words(list+0x200,{0x0f000000,0x0c000000});
  // Guest signal stack storage is not touched by ordinary hardware CALL/RET.
  m.store32(stack,0xabcdef12);f.words(args,{16,0,32,stack});
  auto i=f.h(0xab49e76a,list,list+8,0xffffffffu,args);
  check(i<0x80000000&&f.s->run(10,1)==Scheduler::Result::Complete&&f.poll(i)==3,"valid list descriptor and stall");
  check(f.h(0xab49e76a,list+0x200,0,0xffffffffu,args)==0x80000021,"active signal stack collision");
  check(f.h(0xe0d68148,i,0)==0&&f.s->run(10,1)==Scheduler::Result::Complete&&f.poll(i)==0&&m.load32(stack)==0xabcdef12,"ordinary call and completion");
  auto j=f.h(0xab49e76a,list+0x200,0,0xffffffffu,args);
  check(j<0x80000000&&f.s->run(10,1)==Scheduler::Result::Complete,"completed stack reusable");
  m.store32(args+8,256);check(f.h(0xab49e76a,list,0,0xffffffffu,args)==0x80000104,"depth validation");
  m.store32(args+8,32);m.store32(args+12,stack+1);check(f.h(0xab49e76a,list,0,0xffffffffu,args)==0x80000103,"stack alignment");
  m.store32(args+12,0);check(f.h(0xab49e76a,list,0,0xffffffffu,args)==0x80000103,"missing stack");
  f.words(args,{8,0});check(f.h(0xab49e76a,list+0x200,0,0xffffffffu,args)<0x80000000,"legacy null-context args");
  m.store32(args+4,stack);check(f.h(0xab49e76a,list,0,0xffffffffu,args)==0x80000004,"context save remains explicitly unsupported");
 }
 {F f;f.words(list,{0x2c3f0000,0x2d3f0000,0x33000000,0x36000404,0xa1809000,0xb9000202,0xcd3f8000,0xe2001234,0xe6000006,0x0f000000,0x0c000000});auto id=f.en(list);
  check(f.s->run(10,1)==Scheduler::Result::Complete&&f.poll(id)==0,"documented state initialization");
  check(f.h(0xDC93CFEF,0x2c)==0x2c3f0000&&f.h(0xDC93CFEF,0xb9)==0xb9000202&&f.h(0xDC93CFEF,0xe6)==0xe6000006,"morph/mip/logic register readback");}
 {F f;f.words(list,{0x0e010001,0x0c000000});auto i=f.en(list);check(f.s->run(10,1)==Scheduler::Result::Fault&&f.poll(i)!=0,"unsupported signal mode fails explicitly");}
 {F f;f.words(list,{0x04000001,0x0f000000,0x0c000000});auto i=f.en(list);check(f.s->run(10,1)==Scheduler::Result::Fault&&f.poll(i)!=0,"unsupported rendering must fault");}
 {F f;auto elf=Elf32Image::from_file(argv[1]);ModuleLoader loader(f.r);loader.load("ge",elf,sha256_file(argv[1]),root);module_ge_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"GE PRX linkage");
  for(unsigned n=0;n<130;++n)f.r.memory().store32(list+4*n,0);
  f.words(list+520,{0x10080000,0x01809000,0x0f000000,0x0c000000});AllegrexContext x{};x.pc=root;x.set_gpr(4,list);x.set_gpr(29,sp);x.set_gpr(31,0xfffffff0);auto id=f.s->adopt(x,32);check(f.s->run(50,8)==Scheduler::Result::Complete&&f.s->context(id)->gpr[2]==0&&f.g->registers().vertex==0x08809000&&f.c->now()>=3,"native enqueue and real wait");}
 {F f;constexpr auto src=0x0880b000u,dst=0x04020000u;auto &m=f.r.memory();
  for(unsigned y=0;y<3;++y)for(unsigned x=0;x<8;++x)m.store32(src+(y*8+x)*4,0xff000000|(y<<8)|x);
  f.words(list,{0xb280b000,0xb3080008,0xb4020000,0xb5040010,0xeb000401,0xec000802,0xee000402,0xea000001,0x0f000000,0x0c000000});
  auto i=f.en(list);check(f.s->run(10,1)==Scheduler::Result::Complete&&f.poll(i)==0,"32-bit rectangular transfer");
  check(m.load32(dst+(2*16+2)*4)==0xff000101&&m.load32(dst+(3*16+4)*4)==0xff000203&&m.load32(dst+(2*16+1)*4)==0,"pitched transfer contents and boundaries");
  m.store16(src,0x1234);m.store16(src+2,0xabcd);f.words(list,{0xeb000000,0xec000000,0xee000001,0xea000000,0x0f000000,0x0c000000});i=f.en(list);check(f.s->run(10,1)==Scheduler::Result::Complete&&f.poll(i)==0&&m.load16(dst)==0x1234&&m.load16(dst+2)==0xabcd,"16-bit transfer");
 }
 {F f;auto &m=f.r.memory();m.store32(0x04020000,0x12345678);f.words(list,{0xb2020000,0xb3040008,0xb4220000,0xb5040008,0xeb000000,0xec000000,0xee000001,0xea000001,0x0f000000,0x0c000000});auto i=f.en(list);check(f.s->run(10,1)==Scheduler::Result::Fault&&f.poll(i)!=0&&m.load32(0x04020000)==0x12345678,"overlapping VRAM mirror transfer rejected");}
 std::cout<<"GE EDRAM, FIFO stall/resume, control flow/register state, explicit faults and generated AOT list sync passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
