#include "psp_nativemaker/audio.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_srcaudio_fixture {void register_generated_functions(Runtime &);}
using namespace psprecomp;using namespace psp_nativemaker;
namespace {
constexpr std::uint32_t root=0x08804000,buf=0x08808000,sp=0x08a20000;
void check(bool b,const char*s){if(!b)throw std::runtime_error(s);}
struct F {Runtime r;std::shared_ptr<VirtualClock> clock=install_system_clock(r);std::shared_ptr<SyncObjects> sync=install_sync_objects(r);std::shared_ptr<Scheduler>s=install_scheduler(r,clock,sync,0x08900000,0x08910000);std::shared_ptr<Audio>a=install_audio(r,clock,s);
std::uint32_t call(std::uint32_t nid,std::uint32_t x=0,std::uint32_t y=0,std::uint32_t z=0){AllegrexContext c{};c.set_gpr(4,x);c.set_gpr(5,y);c.set_gpr(6,z);r.invoke_import("sceAudio",nid,c);return c.gpr[2];}
void pcm(std::uint32_t address,int base,int step,unsigned n){for(unsigned i=0;i<n;++i){int v=base+static_cast<int>(i)*step;r.memory().store16(address+i*4,static_cast<std::uint16_t>(v));r.memory().store16(address+i*4+2,static_cast<std::uint16_t>(-v));}}
};}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 {F f;check(f.call(0x38553111,16,22050,2)==0x80000104,"bad length");check(f.call(0x38553111,64,12345,2)==0x8026000a,"bad rate");check(f.call(0x38553111,64,22050,4)==0x80000003,"bad format");check(f.call(0x38553111,64,22050,2)==0,"SRC reserve");check(f.call(0x01562ba3,64)==0x80268002,"shared resource");f.pcm(buf,1000,100,64);check(f.call(0xe0727056,32768,buf)==64,"first queue returns");check(f.call(0x647cef33)==64&&f.call(0x5c37c0ae)==0x80268002,"descriptor count and busy release");f.clock->advance(2903);auto samples=f.a->drain_pcm();check(samples.size()==256,"22050->44100 frame count");check(samples[0]==1000&&samples[1]==-1000&&samples[2]==1050&&samples[3]==-1050&&samples[254]==7300&&samples[255]==-7300,"linear signed resampling");check(f.call(0x647cef33)==0&&f.call(0x43196845)==0,"drained release");check(f.call(0x01562ba3,17)==0&&f.call(0x63f2889c,32)==0,"output2 reserve/change length");f.pcm(buf,321,0,32);check(f.call(0x2d53f36e,32768,buf)==32,"output2 queue");f.clock->advance(726);samples=f.a->drain_pcm();check(samples.size()==64&&samples[0]==321&&samples[1]==-321,"output2 samples");}
 {F f;check(f.call(0x38553111,64,32000,2)==0,"native SRC reserve");f.pcm(buf,1000,0,64);f.pcm(buf+256,2000,0,64);ModuleLoader loader(f.r);auto elf=Elf32Image::from_file(argv[1]);loader.load("srcaudio",elf,sha256_file(argv[1]),root);module_srcaudio_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"native SRC linkage");AllegrexContext x{};x.pc=root;x.set_gpr(4,32768);x.set_gpr(5,buf);x.set_gpr(29,sp);x.set_gpr(31,0xfffffff0);auto id=f.s->adopt(x,32);f.s->schedule_event(100,[&](Scheduler&){check(f.call(0x647cef33)==128,"two DMA descriptors");check(f.call(0xe0727056,32768,buf)==0x80260002,"third rejected");});check(f.s->run(100,4)==Scheduler::Result::Complete,"native SRC waits then returns");check(f.s->context(id)->gpr[2]==64&&f.clock->now()>=2000,"native completion result");auto pcm=f.a->drain_pcm();check(pcm.size()==352,"two resampled blocks");for(unsigned i=0;i<176;++i){int v=i<88?1000:2000;check(pcm[i*2]==v&&pcm[i*2+1]==-v,"queued SRC PCM order");}}
 std::cout<<"SRC/Output2 shared reservation, stereo interpolation, DMA queue and native AOT wait passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
