// Exact scalar raster parity; synthetic assets only.
#include "psp_nativemaker/software_ge.hpp"
#include <bit>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <random>
#include <stdexcept>
#include <tuple>
#include <vector>
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned F=0x04000000,V=0x08810000, W=256;
using Event=std::tuple<bool,unsigned,std::size_t>;
void worker_count(const char* value){
#ifdef _WIN32
    _putenv_s("NATIVEMAKER_RASTER_WORKERS",value);
#else
    setenv("NATIVEMAKER_RASTER_WORKERS",value,1);
#endif
}
void check(bool x,const char*m){if(!x)throw std::runtime_error(m);}
void set(GeRegisters&r,unsigned op,unsigned v){r.command[op]=(op<<24)|v;}
GeRegisters regs(unsigned trial){GeRegisters r;r.vertex=V;set(r,0x12,0x80019c);set(r,0x9d,W);set(r,0xd2,3);set(r,0xd5,(W-1)|((W-1)<<10));set(r,0x50,trial&1);if(trial&2)set(r,0xd4,17|(11<<10));return r;}
void vertex(GuestMemory&m,unsigned i,unsigned c,float x,float y){unsigned a=V+i*16;m.store32(a,c);m.store32(a+4,std::bit_cast<unsigned>(x));m.store32(a+8,std::bit_cast<unsigned>(y));m.store32(a+12,0);}
void observe(void*u,bool w,unsigned a,std::size_t n)noexcept{auto&v=*static_cast<std::vector<Event>*>(u);if(v.size()<v.capacity())v.emplace_back(w,a,n);}
}
int main(){try{
    GuestMemory a,b; SoftwareGe fast,ref(true,true,true,true,true,false,true,false);std::mt19937 rng(4004);unsigned cases=0;std::vector<Event> ea,eb;ea.reserve(300000);eb.reserve(300000);
    for(unsigned t=0;t<240;++t){
        for(auto*m:{&a,&b}){m->set_vram_access_observer(nullptr,nullptr);m->clear_vram_watch_ranges();m->zero(F,W*W*4);}
        for(unsigned i=0;i<3;++i){float x=float(rng()%1024)/4,y=float(rng()%1024)/4;unsigned c=rng();if(t%3==0){x=float(8+i*116)+0.5f;y=x+float(int(rng()%9)-4)/4;}if(t%5==0)y=128.5f;for(auto*m:{&a,&b})vertex(*m,i,c,x,y);}
        ea.clear();eb.clear();if(t%12==0){a.watch_vram_range(F,W*W*4);b.watch_vram_range(F,W*W*4);a.set_vram_access_observer(observe,&ea);b.set_vram_access_observer(observe,&eb);}
        auto ra=regs(t),rb=ra;fast.draw(a,ra,3,3);ref.draw(b,rb,3,3);check(a.vram_bytes()==b.vram_bytes(),"triangle raster VRAM parity");check(ra.vertex==rb.vertex,"vertex stream parity");check(ea==eb&&ea.size()<ea.capacity(),"observer order parity");++cases;
    }
    // Exercise all depth functions, formats, partial color masks, depth
    // writes, and fallback with observers. Nonzero random destination bits
    // expose incorrect preserve/quantization and color/depth ordering.
    unsigned depth_cases=0;constexpr unsigned Z=0x04100000;
    std::vector<std::uint8_t> initial(W*W*4),depth(W*W*2);
    for(unsigned fmt=0;fmt<4;++fmt)for(unsigned fn=0;fn<8;++fn)for(unsigned flags=0;flags<8;++flags){
        for(auto&x:initial)x=static_cast<std::uint8_t>(rng());for(auto&x:depth)x=static_cast<std::uint8_t>(rng());
        for(auto*m:{&a,&b}){m->set_vram_access_observer(nullptr,nullptr);m->clear_vram_watch_ranges();m->copy_in(F,initial);m->copy_in(Z,depth);}
        for(unsigned i=0;i<3;++i){const float x=i==1?226.25f:9.5f,y=i==2?239.75f:11.5f;const unsigned color=rng();for(auto*m:{&a,&b}){vertex(*m,i,color,x,y);m->store32(V+16*i+12,std::bit_cast<unsigned>(float(1234+i*11000)));}}
        auto ra=regs(flags&1);set(ra,0xd2,fmt);set(ra,0x23,1);set(ra,0x9e,Z&0x1ffff0);set(ra,0x9f,W);set(ra,0xde,fn);set(ra,0xe7,(flags>>1)&1);if(flags&4)set(ra,0xe8,0x5511aa);
        ea.clear();eb.clear();if(flags==7){for(auto*m:{&a,&b}){m->watch_vram_range(F,W*W*4);m->watch_vram_range(Z,W*W*2);}a.set_vram_access_observer(observe,&ea);b.set_vram_access_observer(observe,&eb);}
        auto rb=ra;fast.draw(a,ra,3,3);ref.draw(b,rb,3,3);check(a.vram_bytes()==b.vram_bytes(),"simple depth/color exact VRAM parity");check(ra.vertex==rb.vertex,"depth vertex parity");check(ea==eb&&ea.size()<ea.capacity(),"depth observer parity");++depth_cases;
    }
    std::cout<<"simple depth cases="<<depth_cases<<" exact VRAM and observer parity\n";
    // Large triangles qualify for row workers. Compare identical direct
    // serial and four-worker paths, including complex fragment operations,
    // stencil/depth failure, masks, dither and observed fallback.
    unsigned parallel_cases=0;
    for(unsigned fmt=0;fmt<4;++fmt)for(unsigned fn=0;fn<8;++fn)for(unsigned flags=0;flags<8;++flags){
        for(auto&x:initial)x=static_cast<std::uint8_t>(rng());for(auto&x:depth)x=static_cast<std::uint8_t>(rng());
        for(auto*m:{&a,&b}){m->set_vram_access_observer(nullptr,nullptr);m->clear_vram_watch_ranges();m->copy_in(F,initial);m->copy_in(Z,depth);}
        for(unsigned i=0;i<3;++i){const float x=i==1?256.f:0.f,y=i==2?256.f:0.f;const unsigned color=rng();for(auto*m:{&a,&b}){vertex(*m,i,color,x,y);m->store32(V+16*i+12,std::bit_cast<unsigned>(float(1234+i*11000)));}}
        auto ra=regs(flags&1);set(ra,0xd2,fmt);set(ra,0x23,1);set(ra,0x9e,Z&0x1ffff0);set(ra,0x9f,W);set(ra,0xde,fn);set(ra,0xe7,(flags>>1)&1);
        if(flags&4)set(ra,0xe8,0x5511aa);
        set(ra,0x21,1);set(ra,0xdf,0x32);set(ra,0x22,1);set(ra,0xdb,0xff8005);set(ra,0x20,1);set(ra,0xe2,0x1234);set(ra,0xe3,0xfedc);
        if(fmt&&flags&2){set(ra,0x24,1);set(ra,0xdc,0xff8005);set(ra,0xdd,0x030201);}
        ea.clear();eb.clear();if(flags==7){for(auto*m:{&a,&b}){m->watch_vram_range(F,W*W*4);m->watch_vram_range(Z,W*W*2);}a.set_vram_access_observer(observe,&ea);b.set_vram_access_observer(observe,&eb);}
        auto rb=ra;worker_count("1");fast.draw(a,ra,3,3);worker_count("4");fast.draw(b,rb,3,3);check(a.vram_bytes()==b.vram_bytes(),"parallel complex raster exact VRAM parity");check(ra.vertex==rb.vertex,"parallel vertex parity");check(ea==eb&&ea.size()<ea.capacity(),"parallel observer fallback parity");++parallel_cases;
    }
    worker_count("1");std::cout<<"parallel raster cases="<<parallel_cases<<" exact VRAM and observer parity\n";
    for(auto*m:{&a,&b}){m->set_vram_access_observer(nullptr,nullptr);m->clear_vram_watch_ranges();m->zero(F,W*W*4);vertex(*m,0,0xff008080,1.5f,1.5f);vertex(*m,1,0xff808000,254.5f,254.5f);vertex(*m,2,0xff808080,253.5f,255.5f);}
    auto bench=[&](SoftwareGe&ge,GuestMemory&m){auto start=std::chrono::steady_clock::now();for(unsigned i=0;i<250;++i){auto r=regs(1);ge.draw(m,r,3,3);}return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();};
    for(unsigned i=0;i<3;++i){double f,r;if(i&1){f=bench(fast,a);r=bench(ref,b);}else{r=bench(ref,b);f=bench(fast,a);}check(a.vram_bytes()==b.vram_bytes(),"thin benchmark parity");std::cout<<"thin_raster_pair reference_ms="<<r<<" fast_ms="<<f<<'\n';}
    std::cout<<"raster span cases="<<cases<<" exact whole VRAM and observer parity\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
