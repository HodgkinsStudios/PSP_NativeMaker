#include "psp_nativemaker/sas.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
#include <bit>
namespace psprecomp::module_sas_fixture {void register_generated_functions(Runtime &);}
using namespace psprecomp;using namespace psp_nativemaker;
namespace {
constexpr std::uint32_t root=0x08804000,core=0x08808000,src=0x08809000,out=0x0880b000,sp=0x08a20000;
void check(bool b,const char*msg){if(!b)throw std::runtime_error(msg);}
struct F {Runtime r;std::shared_ptr<VirtualClock> c=install_system_clock(r);std::shared_ptr<SyncObjects> sy=install_sync_objects(r);std::shared_ptr<Scheduler>s=install_scheduler(r,c,sy,0x08900000,0x08910000);std::shared_ptr<Sas>sas=install_sas(r,c,s);
 std::uint32_t call(std::uint32_t nid,std::uint32_t b=0,std::uint32_t d=0,std::uint32_t e=0,std::uint32_t f=0,std::uint32_t g=0,std::uint32_t h=0){AllegrexContext ctx{};ctx.set_gpr(4,core);ctx.set_gpr(5,b);ctx.set_gpr(6,d);ctx.set_gpr(7,e);ctx.set_gpr(29,sp);r.memory().store32(sp+16,f);r.memory().store32(sp+20,g);r.memory().store32(sp+24,h);r.invoke_import("sceSasCore",nid,ctx);return ctx.gpr[2];}
 void init(){check(call(0x42778a9f,64,32,0,44100)==0,"init");}
 int sample(unsigned i,unsigned ch=0){return std::bit_cast<std::int16_t>(r.memory().load16(out+i*4+ch*2));}
 void block(unsigned off,unsigned header,unsigned flags,unsigned packed){auto p=src+off;r.memory().store8(p,header);r.memory().store8(p+1,flags);for(unsigned i=2;i<16;++i)r.memory().store8(p+i,packed);}
};
}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 {F f;check(f.call(0x68a46b95)==0x80420100,"not initialized");check(f.call(0x42778a9f,65,32,0,44100)==0x80420001,"invalid grain");check(f.call(0x42778a9f,64,32,1,44100)==0x80420003,"raw mode not implemented");f.init();check(f.call(0x68a46b95)==0xffffffff,"initial end flags");
  for(unsigned i=0;i<64;++i)f.r.memory().store16(src+2*i,static_cast<unsigned>(1000+100*i));check(f.call(0xe1cd9561,0,src,64,0xffffffff)==0,"PCM source");check(f.call(0x440ca7d8,0,0x1000,static_cast<unsigned>(-2048),0,0)==0,"signed panning");check(f.call(0xad84d37f,0,0x800)==0,"half pitch");check(f.call(0x76f01aca,0)==0,"key on");
  f.r.memory().store16(src,0);check(f.call(0xa3589d81,out)==0,"grain");check(f.sample(0)==1000&&f.sample(1)==1050&&f.sample(2,1)==-550&&f.sample(63)==4150,"PCM snapshot and fractional stepping");check(f.call(0x68a46b95)==0xfffffffe,"playing flag");check(f.call(0x787d04d5,1,1)==0&&f.call(0x2c8e6ab3)==1,"pause");check(f.call(0xa3589d81,out)==0&&f.sample(0)==0,"paused silence");check(f.call(0x787d04d5,1,0)==0,"unpause");check(f.call(0xa3589d81,out)==0&&f.sample(0)==4200&&f.call(0x68a46b95)==0xffffffff,"resume and end");}
 {F f;f.init();f.block(0,0x0c,0,0x71);f.block(16,0x1c,1,0x11);check(f.call(0x99944089,0,src,32,0)==0&&f.call(0x76f01aca,0)==0,"VAG load/key");check(f.call(0xa3589d81,out)==0,"VAG mix");check(f.sample(0)==1&&f.sample(1)==7&&f.sample(28)==7&&f.sample(29)==7&&f.sample(56)==0,"ADPCM nibble and predictor decode");check(f.call(0x68a46b95)==0xffffffff,"ADPCM end flag");f.block(0,0xfc,0,0);check(f.call(0x99944089,0,src,16,0)==0x80420014,"reject unknown predictor");}
 {F f;f.init();f.block(0,0x00,6,0x11);f.block(16,0x00,3,0x22);check(f.call(0x99944089,0,src,32,1)==0&&f.call(0x76f01aca,0)==0,"VAG loop");check(f.call(0xa3589d81,out)==0&&f.sample(0)==4096&&f.sample(28)==8192&&f.sample(56)==4096,"VAG loop start/end");check(f.call(0x68a46b95)==0xfffffffe&&f.call(0xa0cf2fa4,0)==0,"loop keyoff");check(f.call(0xa3589d81,out)==0&&f.sample(0)==0,"immediate release reference");}
 {F f;f.init();for(unsigned i=0;i<64;++i)f.r.memory().store16(src+2*i,30000);for(unsigned v=0;v<2;++v){check(f.call(0xe1cd9561,v,src,64,0)==0,"source");check(f.call(0x76f01aca,v)==0,"key");}for(unsigned i=0;i<128;++i)f.r.memory().store16(out+2*i,static_cast<std::uint16_t>(-1000));check(f.call(0x50a14dfc,out,4096,4096)==0&&f.sample(0)==32767,"saturated mix with input");check(f.call(0xa3589d81,out+1)==0x80420005,"bad output pointer");F other;other.init();check(other.call(0x68a46b95)==0xffffffff,"isolated SAS instances");}
 {F f;f.init();for(unsigned i=0;i<64;++i)f.r.memory().store16(src+2*i,16000);
  check(f.call(0xe1cd9561,0,src,64,0)==0,"envelope source");
  check(f.call(0x019b25eb,0,15,0x10000000,0x10000000,0,0x01000000)==0,"ADSR rates");
  check(f.call(0x9ec3676a,0,15,0,1,1,1)==0,"ADSR linear modes");
  check(f.call(0x5f9529f6,0,0x20000000)==0,"sustain height");
  check(f.call(0x019b25eb,0,8,0,0,0,0xffffffff)==0x80420019,"invalid release rate");
  check(f.call(0x9ec3676a,0,1,1)==0x80420013,"invalid attack mode");
  check(f.call(0x76f01aca,0)==0&&f.call(0x74ae582a,0)==0,"attack starts zero");
  check(f.call(0xa3589d81,out)==0&&f.sample(0)==4000&&f.sample(3)==16000&&f.sample(4)==12000&&f.sample(5)==8000&&f.sample(63)==8000,"attack decay sustain samples");
  check(f.call(0x74ae582a,0)==0x20000000,"sustain query");
  check(f.call(0x787d04d5,1,1)==0&&f.call(0xa3589d81,out)==0&&f.sample(0)==0&&f.call(0x74ae582a,0)==0x20000000,"pause freezes envelope");
  check(f.call(0x787d04d5,1,0)==0&&f.call(0xa0cf2fa4,0)==0&&f.call(0x68a46b95)==0xfffffffe,"keyoff releases not immediate");
  check(f.call(0xa3589d81,out)==0&&f.sample(0)==7750&&f.sample(30)==250&&f.sample(31)==0&&f.call(0x68a46b95)==0xffffffff,"release tail and end");
  check(f.call(0xcbcd4f79,0,0x000f,0x4000|0x1fc0|30)==0,"simple ADSR");
  check(f.call(0xcbcd4f79,0,0,0x2000)==0x80420013,"simple ADSR invalid bit");
  check(f.call(0x76f01aca,0)==0&&f.call(0xa3589d81,out)==0&&f.sample(63)==16000,"simple ADSR sustain");
  check(f.call(0xa0cf2fa4,0)==0&&f.call(0xa3589d81,out)==0&&f.sample(0)==0,"simple release");}
 {F f;f.init();check(f.call(0xb7660a23,0,64)==0x80420011,"noise invalid freq");check(f.call(0xb7660a23,0,63)==0&&f.call(0x76f01aca,0)==0,"noise key");check(f.call(0xa3589d81,out)==0,"noise grain");bool varies=false;for(unsigned i=1;i<64;++i)varies|=f.sample(i)!=f.sample(0);check(varies,"noise varies");F other;other.init();check(other.call(0xb7660a23,0,63)==0&&other.call(0x76f01aca,0)==0&&other.call(0xa3589d81,out)==0,"independent noise");for(unsigned i=0;i<64;++i)check(f.sample(i)==other.sample(i),"deterministic independent noise");}
 {F f;f.init();f.r.memory().store16(src,16000);for(unsigned i=1;i<64;++i)f.r.memory().store16(src+2*i,0);
  check(f.call(0x33d4ab37,4)==0x80420020,"unimplemented room preset rejected");
  check(f.call(0x33d4ab37,7)==0&&f.call(0x267a6dd2,0,64)==0&&f.call(0xd5a229c9,4096,4096)==0,"delay configuration");
  check(f.call(0x267a6dd2,128,0)==0x80420022&&f.call(0x267a6dd2,0,128)==0x80420021&&f.call(0xd5a229c9,4097,0)==0x80420023,"effect bounds");
  check(f.call(0xf983b186,0,1)==0&&f.call(0xe1cd9561,0,src,64,0xffffffff)==0&&f.call(0x440ca7d8,0,4096,4096,4096,2048)==0&&f.call(0x76f01aca,0)==0,"wet impulse setup");
  check(f.call(0xa3589d81,out)==0&&f.sample(0)==0&&f.sample(44)==0&&f.sample(45)==16000&&f.sample(45,1)==8000,"delay impulse");
  check(f.call(0xa3589d81,out)==0&&f.sample(26)==8000&&f.sample(26,1)==4000,"feedback across grains");
  check(f.call(0x33d4ab37,0xffffffff)==0&&f.call(0xa3589d81,out)==0&&f.sample(7)==0,"disable clears delay");
  check(f.call(0x33d4ab37,6)==0&&f.call(0xf983b186,1,1)==0&&f.call(0x76f01aca,0)==0,"echo dry wet");
  check(f.call(0xa3589d81,out)==0&&f.sample(0)==16000&&f.sample(45)==16000,"dry and echo");
  check(f.call(0xa3589d81,out)==0&&f.sample(26)==4000&&f.sample(26,1)==8000,"cross-feedback");}
 {F f;f.init();for(unsigned i=0;i<64;++i)f.r.memory().store16(src+2*i,4321);check(f.call(0xe1cd9561,0,src,64,0xffffffff)==0&&f.call(0x76f01aca,0)==0,"native voice");ModuleLoader loader(f.r);auto elf=Elf32Image::from_file(argv[1]);loader.load("sas",elf,sha256_file(argv[1]),root);module_sas_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"native SAS linkage");AllegrexContext x{};x.pc=root;x.set_gpr(4,core);x.set_gpr(5,out);x.set_gpr(29,sp);x.set_gpr(31,0xfffffff0);auto id=f.s->adopt(x,32);
  f.s->schedule_event(10,[&](Scheduler&){check(f.sample(0)==0,"mix not completed early");check(f.call(0x68a46b95)==0x80420030,"concurrent grain busy");});
  check(f.s->run(100,8)==Scheduler::Result::Complete&&f.s->context(id)->gpr[2]==0&&f.c->now()>=32,"native grain completion wait");check(f.sample(0)==4321&&f.sample(63,1)==4321&&f.call(0x68a46b95)==0xffffffff,"native PCM grain");}
 std::cout<<"SAS PCM, VAG, looping, fixed-point pitch, signed mix, flags and native AOT scheduled grain passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
