#include "psp_nativemaker/audio.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
#include <algorithm>
namespace psprecomp::module_audio_fixture {void register_generated_functions(Runtime &);}
using namespace psprecomp;using namespace psp_nativemaker;
namespace {
constexpr std::uint32_t root=0x08804000,buf=0x08808000,sp=0x08a20000;
void check(bool v,const char *what){if(!v)throw std::runtime_error(what);}
struct Fixture {Runtime r;std::shared_ptr<VirtualClock> clock=install_system_clock(r);std::shared_ptr<SyncObjects> sync=install_sync_objects(r);std::shared_ptr<Scheduler> s=install_scheduler(r,clock,sync,0x08900000,0x08910000);std::shared_ptr<Audio> audio=install_audio(r,clock,s);
    std::uint32_t call(std::uint32_t nid,std::uint32_t a=0,std::uint32_t b=0,std::uint32_t d=0,std::uint32_t e=0){AllegrexContext c{};c.set_gpr(4,a);c.set_gpr(5,b);c.set_gpr(6,d);c.set_gpr(7,e);r.invoke_import("sceAudio",nid,c);return c.gpr[2];}
    void pcm(std::uint32_t ptr,int l,int right){for(unsigned i=0;i<64;++i){r.memory().store16(ptr+i*4,static_cast<std::uint16_t>(l));r.memory().store16(ptr+i*4+2,static_cast<std::uint16_t>(right));}}
};
}
int main(int argc,char **argv){if(argc!=2)return 2;try{
    {Fixture f;auto c=[&](auto ...args){return f.call(args...);};
        check(c(0x5ec81c55u,0u,65u,0u)==0x80260006,"length alignment");check(c(0x5ec81c55u,0u,64u,1u)==0x80260007,"format validation");
        check(c(0x5ec81c55u,0xffffffffu,64u,0u)==0&&c(0x5ec81c55u,0xffffffffu,64u,0x10u)==1,"auto reserve");
        check(c(0x5ec81c55u,0u,64u,0u)==0x80268002,"double reserve");
        for(unsigned i=2;i<8;++i)check(c(0x5ec81c55u,0xffffffffu,64u,0u)==i,"eight channels");
        check(c(0x5ec81c55u,0xffffffffu,64u,0u)==0x80260005,"exhaustion");
        f.pcm(buf,30000,-30000);for(unsigned i=0;i<64;++i)f.r.memory().store16(buf+256+i*2,20000);
        check(c(0xe2d56b2du,0u,0x8000u,0x8000u,buf)==64,"stereo enqueue");check(c(0xe2d56b2du,0u,0x8000u,0x8000u,buf)==0x80260002,"busy nonblocking");
        check(c(0xe2d56b2du,1u,0x8000u,0x4000u,buf+256)==64,"mono panning");
        f.pcm(buf,1,1);f.clock->advance(1000);check(c(0xe9d97901u,0u)==20,"44 samples elapsed");auto pcm=f.audio->drain_pcm();check(pcm.size()==88,"sample timeline");for(unsigned i=0;i<44;++i)check(pcm[i*2]==32767&&pcm[i*2+1]==-20000,"mix clipping, panning, immutable snapshot");
        f.clock->advance(452);check(c(0xb011922fu,0u)==0,"64 frames elapsed");pcm=f.audio->drain_pcm();check(pcm.size()==40,"fractional carry");
        check(c(0x6fc46853u,0u)==0&&c(0xe9d97901u,0u)==0x80260008,"release");check(c(0xcb2e439eu,1u,128u)==0&&c(0x95fd0c2du,1u,0u)==0,"reconfigure");check(c(0xb7e1d8e7u,1u,0x9000u,0u)==0x8026000b,"volume bounds");
        check(c(0x8c1009b2u,1u,0x8000u,buf+1)==0x80000103,"pointer validation");
        f.clock->advance(2000000);pcm=f.audio->drain_pcm();check(pcm.size()==88200&&f.audio->dropped_frames()==44100,"bounded catchup");check(std::all_of(pcm.begin(),pcm.end(),[](auto v){return v==0;}),"underrun silence");
    }
    {Fixture f;ModuleLoader loader(f.r);auto elf=Elf32Image::from_file(argv[1]);loader.load("audio",elf,sha256_file(argv[1]),root);module_audio_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"native audio PRX imports");check(f.call(0x5ec81c55u,0,64,0)==0,"reserve");f.pcm(buf,1000,-1000);f.pcm(buf+256,2000,-2000);
        AllegrexContext ctx{};ctx.pc=root;ctx.set_gpr(4,buf);ctx.set_gpr(29,sp);ctx.set_gpr(31,0xfffffff0);auto id=f.s->adopt(ctx,32);
        check(f.s->run(100,4)==Scheduler::Result::Complete,"generated audio blocking completion");check(f.s->context(id)->gpr[2]==64&&f.clock->now()>=2903,"native result and wait");auto pcm=f.audio->drain_pcm();check(pcm.size()>=256,"two buffers rendered");for(unsigned i=0;i<128;++i){int v=i<64?1000:2000;check(pcm[i*2]==v&&pcm[i*2+1]==-v,"native sequential PCM");}
    }
    {Fixture f;ModuleLoader loader(f.r);auto elf=Elf32Image::from_file(argv[1]);loader.load("audio",elf,sha256_file(argv[1]),root);module_audio_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"cancel fixture link");check(f.call(0x5ec81c55u,0,64,0)==0,"reserve");f.pcm(buf,1000,-1000);f.pcm(buf+256,2000,-2000);
        f.s->schedule_event(500,[&](Scheduler &){check(f.call(0x6fc46853u,0)==0,"release during wait");check(f.call(0x5ec81c55u,0,64,0)==0,"re-reserve during wait");});
        AllegrexContext ctx{};ctx.pc=root;ctx.set_gpr(4,buf);ctx.set_gpr(29,sp);ctx.set_gpr(31,0xfffffff0);auto id=f.s->adopt(ctx,32);
        check(f.s->run(100,4)==Scheduler::Result::Complete,"release wakes waiter");check(f.s->context(id)->gpr[2]==0x80260008&&f.clock->now()<1452,"stale waiter rejected; stale completion removed");check(f.call(0xe9d97901u,0)==0,"new owner empty");
    }
    std::cout<<"Audio reservation, mono/stereo mixing, timing, clipping, bounded history and native AOT blocking output passed\n";return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
