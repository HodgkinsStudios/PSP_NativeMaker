#include "psp_nativemaker/display.hpp"
#include "psp_nativemaker/controller.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
#include <array>
#include <algorithm>
#include <sstream>
namespace psprecomp::module_display_fixture {void register_generated_functions(Runtime &);}
using namespace psprecomp;using namespace psp_nativemaker;
namespace {
constexpr std::uint32_t root=0x08804000,buf=0x08808000,sp=0x08a20000;
void check(bool v,const char *what){if(!v)throw std::runtime_error(what);}
std::uint32_t call(Runtime &r,const char *lib,std::uint32_t nid,std::uint32_t a=0,std::uint32_t b=0,std::uint32_t d=0,std::uint32_t e=0){AllegrexContext c{};c.set_gpr(4,a);c.set_gpr(5,b);c.set_gpr(6,d);c.set_gpr(7,e);r.invoke_import(lib,nid,c);return c.gpr[2];}
struct Fixture {Runtime r;std::shared_ptr<VirtualClock> clock=install_system_clock(r);std::shared_ptr<SyncObjects> sync=install_sync_objects(r);std::shared_ptr<Scheduler> s=install_scheduler(r,clock,sync,0x08900000,0x08910000);std::shared_ptr<Display> d=install_display(r,clock,s);std::shared_ptr<Controller> c=install_controller(r,clock,s);};
void pixel(const std::vector<std::uint8_t>& p,unsigned x,unsigned y,std::array<unsigned,4> expected){for(unsigned i=0;i<4;++i)check(p[(y*480+x)*4+i]==expected[i],"LCD pixel conversion");}
void mode(Runtime &r,AllegrexContext &c){c.set_gpr(4,0);c.set_gpr(5,480);c.set_gpr(6,272);r.invoke_import("sceDisplay",0x0E20F177,c);c.pc+=4;}
void wait_blank(Runtime &r,AllegrexContext &c){check(c.gpr[2]==0,"SetMode wait result");r.invoke_import("sceDisplay",0x36CDFADE,c);check(c.gpr[2]==1,"already in VBlank");c.set_gpr(4,2);r.invoke_import("sceDisplay",0x40F1469C,c);c.pc+=4;}
void done(Runtime &,AllegrexContext &c){check(c.gpr[2]==0,"multi vblank wait result");c.pc=0xfffffff0u;}
}
int main(int argc,char **argv){if(argc!=2)return 2;try{
    check(LcdTiming::start(1)==15914&&LcdTiming::start(2)==32597,"rational vblank boundary");
    check(LcdTiming::vcount(15913)==0&&LcdTiming::vcount(15914)==1&&LcdTiming::in_vblank(15914)&&!LcdTiming::in_vblank(16684),"blank timing");
    check(LcdTiming::vcount(1001000000)==60000,"no rounded period drift");
    {
        Fixture f;auto &m=f.r.memory();auto c=[&](auto nid,auto a=0u,auto b=0u,auto d=0u,auto e=0u){return call(f.r,"sceDisplay",nid,a,b,d,e);};
        constexpr auto frame=0x04080000u; m.store32(frame,0x78563412);m.store32(frame+512*4,0x00030201);
        check(c(0x289D82FEu,frame,512u,3u,1u)==0,"latch framebuffer");check(f.d->framebuffer().address==0x04000000&&f.d->framebuffer(true).address==frame,"pending buffer");
        check(c(0xEEDA2E54u,buf,buf+4,buf+8,1u)==0&&m.load32(buf)==frame&&m.load32(buf+4)==512&&m.load32(buf+8)==3,"get pending framebuffer");
        f.clock->advance(LcdTiming::start(1));check(f.d->framebuffer().address==frame,"latch at vblank");auto image=f.d->capture_rgba();pixel(image,0,0,{0x12,0x34,0x56,255});pixel(image,0,1,{1,2,3,255});
        struct Reads{unsigned n=0;bool valid=true;};Reads reads;auto observer=[](void*u,bool write,std::uint32_t off,std::size_t size)noexcept{auto&r=*static_cast<Reads*>(u);if(write||size!=1920||off!=0x80000+r.n*2048)r.valid=false;++r.n;};m.set_vram_access_observer(observer,&reads);m.watch_vram_range(frame,272*512*4);
        std::vector<std::uint8_t> direct8888(Display::rgba_bytes+8,0x7f);f.d->capture_rgba(direct8888);check(reads.valid&&reads.n==272,"direct scanout preserves scanline observer width/order");check(std::equal(image.begin(),image.end(),direct8888.begin())&&std::all_of(direct8888.end()-8,direct8888.end(),[](auto v){return v==0x7f;}),"direct 8888 exact scanout/tail");m.set_vram_access_observer(nullptr,nullptr);
        for(unsigned fmt=0;fmt<3;++fmt){m.store16(frame,fmt==0?0x07e0:fmt==1?0x7c00:0x000f);check(c(0x289D82FEu,frame,512u,fmt,1u)==0,"16-bit latch");f.clock->advance(LcdTiming::start(f.d->frame_count()+1)-f.clock->now());pixel(f.d->capture_rgba(),0,0,fmt==0?std::array<unsigned,4>{0,255,0,255}:fmt==1?std::array<unsigned,4>{0,0,255,255}:std::array<unsigned,4>{255,0,0,255});}
        check(c(0x289D82FEu,frame+1,512u,2u,0u)==0x80000103,"misalignment");check(c(0x289D82FEu,frame,511u,2u,1u)==0x80000104,"stride validation");check(c(0x289D82FEu,frame,512u,4u,1u)==0x80000108,"format validation");check(c(0x289D82FEu,0u,512u,2u,0u)==0,"screen off");pixel(f.d->capture_rgba(),0,0,{0,0,0,255});std::vector<uint8_t> direct(Display::rgba_bytes+16,0x7f);f.d->capture_rgba(direct);check(std::equal(direct.begin(),direct.begin()+Display::rgba_bytes,f.d->capture_rgba().begin()),"direct capture parity");check(std::all_of(direct.end()-16,direct.end(),[](auto v){return v==0x7f;}),"direct capture tail untouched");bool small=false;try{f.d->capture_rgba(std::span<uint8_t>(direct.data(),1));}catch(const std::invalid_argument&){small=true;}check(small,"small direct capture rejected");
        f.r.register_function(root,mode,"mode");f.r.register_function(root+4,wait_blank,"wait");f.r.register_function(root+8,done,"done");AllegrexContext ctx{};ctx.pc=root;ctx.set_gpr(29,sp);f.s->adopt(ctx,32);auto before=f.d->frame_count();check(f.s->run(20,1)==Scheduler::Result::Complete&&f.d->frame_count()==before+3,"mode wait and multi vblank wait");
    }
    {
        Fixture f;ModuleLoader loader(f.r);auto elf=Elf32Image::from_file(argv[1]);loader.load("lcdctrl",elf,sha256_file(argv[1]),root);module_display_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"display PRX imports");
        auto c=[&](std::uint32_t nid,std::uint32_t a=0,std::uint32_t b=0){return call(f.r,"sceCtrl",nid,a,b);};
        check(c(0x1F4011E6,1)==0&&c(0x1F4011E6,2)==0x80000107,"analog mode");check(c(0x6A2774F3,5554)==0x800001fe,"cycle bounds");
        std::istringstream text("# buttons/axes\n10000 0x4000 0 255\n20000 32 255 0 # second sample");auto events=parse_controller_replay(text);auto replay=schedule_controller_replay(f.c,f.s,events);
        AllegrexContext ctx{};ctx.pc=root;ctx.set_gpr(4,buf);ctx.set_gpr(29,sp);ctx.set_gpr(31,0xfffffff0);auto id=f.s->adopt(ctx,32);
        check(f.s->run(50,8)==Scheduler::Result::Complete,"generated display wait and controller read");auto &m=f.r.memory();check(m.load32(buf)==LcdTiming::start(1)&&m.load32(buf+4)==0x4000&&m.load8(buf+8)==0&&m.load8(buf+9)==255,"first sampled input");check(m.load32(buf+16)==LcdTiming::start(2)&&m.load32(buf+20)==0x20&&m.load8(buf+24)==255&&m.load8(buf+25)==0,"second read waited for fresh sample");check(f.s->context(id)->gpr[2]==1&&f.clock->now()>=LcdTiming::start(2),"guest return count/time");check(replay->requested==2&&replay->applied==2&&replay->last_requested_us==20000&&replay->last_applied_us==20000,"native controller replay exact applied count/time");
        check(c(0xC152080A,buf+32,2)==2&&m.load32(buf+36)==~0x4000u&&m.load32(buf+52)==~0x20u,"negative non-consuming history");check(c(0x0B588501,buf+64)==2&&m.load32(buf+64)==0x4020&&m.load32(buf+68)==0x4000&&m.load32(buf+72)==0x4020,"latch transitions");check(c(0xB1D0E5CD,buf+64)==0,"latch reset");
        check(c(0x6A2774F3,6000)==0&&c(0x1F4011E6,0)==1,"cycle and digital mode");auto t=f.clock->now()+6000;f.clock->advance(6000);check(c(0x3A622550,buf,1)==1&&m.load32(buf)==t&&m.load8(buf+8)==128&&m.load8(buf+9)==128,"periodic digital sample");
        f.clock->advance(6000*1000);check(c(0x3A622550,buf,64)==64&&m.load32(buf+63*16)==f.clock->now()&&m.load32(buf)==f.clock->now()-63*6000,"bounded history catchup");check(c(0x3A622550,buf,65)==0x80000104,"count bounds");check(c(0x3A622550,buf+1,1)==0x80000103,"pointer bounds");
    }
    {Fixture f;std::istringstream text("50000 0x4000 128 128\n");auto ev=parse_controller_replay(text);auto status=schedule_controller_replay(f.c,f.s,ev);check(f.s->run(10,1)==Scheduler::Result::Complete&&f.clock->now()==0&&status->applied==0,"replay passive after guest completion");}
    for(std::string bad:{"1 0 256 0","1 0x2 128 128","2 0 0 0\n1 0 0 0","1 0 0 0\n1 0 0 0","-1 0 0 0","1 0 0 0 2","1 0 0"}){std::istringstream in(bad);bool rejected=false;try{(void)parse_controller_replay(in);}catch(const std::invalid_argument&){rejected=true;}check(rejected,"invalid controller replay rejected");}
    std::cout<<"LCD rational timing, four scanout formats, latch and mode waits, generated AOT controller blocking reads, history and latches passed\n";return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
