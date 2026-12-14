// Independent NM094 geometry-path differential. No commercial assets.
#include "psp_nativemaker/software_ge.hpp"
#include <algorithm>
#include <bit>
#include <iostream>
#include <random>
#include <stdexcept>
#include <tuple>
#include <vector>
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned F=0x04000000,V=0x08810000,I=0x08820000;
void check(bool b,const char*s){if(!b)throw std::runtime_error(s);}
void set(GeRegisters&r,unsigned op,unsigned data){r.command[op]=(op<<24)|data;}
void f24(GeRegisters&r,unsigned op,float f){set(r,op,std::bit_cast<unsigned>(f)>>8);}
GeRegisters regs(unsigned v,unsigned index_addr,unsigned idx,unsigned trial){GeRegisters r;r.vertex=v;r.index=index_addr;set(r,0x12,0x19c|(idx<<11));set(r,0x9d,64);set(r,0xd2,trial%4);set(r,0xd5,63|(63<<10));
    r.world.values=r.view.values={1,0,0,0,1,0,0,0,1,0,0,0};r.world.written=r.view.written=0xfff;
    r.projection.values=trial&1?std::array<float,16>{1,0,0,0,0,1,0,0,0,0,0,1,0,0,0,0}:std::array<float,16>{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};r.projection.written=0xffff;
    f24(r,0x42,30);f24(r,0x43,30);f24(r,0x44,100);f24(r,0x45,32);f24(r,0x46,32);f24(r,0x47,200);set(r,0x1c,(trial>>1)&1);set(r,0x50,(trial>>2)&1);set(r,0x1d,(trial>>3)&1);set(r,0x9b,(trial>>4)&1);return r;
}
using Event=std::tuple<bool,unsigned,std::size_t>;
void observe(void*u,bool w,unsigned a,std::size_t n)noexcept{auto&v=*static_cast<std::vector<Event>*>(u);if(v.size()<v.capacity())v.emplace_back(w,a,n);}
void vertex(GuestMemory&m,unsigned a,unsigned color,float x,float y,float z){m.store32(a,color);m.store32(a+4,std::bit_cast<unsigned>(x));m.store32(a+8,std::bit_cast<unsigned>(y));m.store32(a+12,std::bit_cast<unsigned>(z));}
std::string render(SoftwareGe&ge,GuestMemory&m,GeRegisters&r,unsigned prim,unsigned count){try{ge.draw(m,r,prim,count);return {};}catch(const std::exception&e){return e.what();}}
}
int main(){try{
    GuestMemory a,b;SoftwareGe fast(true,true,true,true,true,false,true),oracle(true,true,true,true,true,false,false,false);std::mt19937 rng(94);unsigned cases=0,observed_cases=0;std::uint64_t observed_events=0;
    std::vector<Event> ea,eb;ea.reserve(100000);eb.reserve(100000);
    for(unsigned trial=0;trial<480;++trial){
        const unsigned mode=trial%5,idx=(trial/5)%3,count=12,prim=3+(trial/15)%3;
        // RAM cached/uncached aliases and EDRAM aliases, including a stream
        // crossing a physical mirror boundary. The source is live guest data.
        const unsigned v=mode==0?V:mode==1?V|0x40000000u:mode==2?0x041fffc0u:mode==3?0x44480000u:0x08810000u;
        const unsigned ix=mode==2||mode==3?0x04190000u:I|((mode==1)?0x40000000u:0);
        for(auto*m:{&a,&b}){m->set_vram_access_observer(nullptr,nullptr);m->clear_vram_watch_ranges();m->zero(F,64*64*4);}
        for(unsigned i=0;i<count;++i){auto f=[&](){return float(int(rng()%97)-48)/32.f;};auto x=f(),y=f(),z=f();unsigned c=rng();if(trial%11==0)z=1.f;for(auto*m:{&a,&b})vertex(*m,v+i*16,c,x,y,z);}
        if(idx)for(unsigned i=0;i<count;++i){unsigned n=rng()%count;for(auto*m:{&a,&b})if(idx==1)m->store8(ix+i,n);else m->store16(ix+i*2,n);}
        ea.clear();eb.clear();if(mode==2||mode==3){a.watch_vram_range(v,count*16);b.watch_vram_range(v,count*16);a.watch_vram_range(ix,count*2);b.watch_vram_range(ix,count*2);a.set_vram_access_observer(observe,&ea);b.set_vram_access_observer(observe,&eb);}
        auto ra=regs(v,ix,idx,trial),rb=ra;auto fa=render(fast,a,ra,prim,count),fb=render(oracle,b,rb,prim,count);
        check(fa==fb,"geometry fault parity");check(ra.vertex==rb.vertex&&ra.index==rb.index,"geometry stream parity");check(a.vram_bytes()==b.vram_bytes(),"geometry whole VRAM parity");check(ea==eb,"geometry observer order parity");if(mode==2||mode==3){check(!ea.empty()&&ea.size()<ea.capacity(),"observer evidence");++observed_cases;observed_events+=ea.size();}++cases;
    }
    // Same first failed plane, boundary vertices, and mixed failures.
    unsigned plane_cases=0;
    for(unsigned trial=0;trial<96;++trial){
        for(auto*m:{&a,&b}){m->set_vram_access_observer(nullptr,nullptr);m->clear_vram_watch_ranges();m->zero(F,64*64*4);}
        const unsigned plane=trial%6;const float direction=plane%2?1.f:-1.f;
        for(unsigned i=0;i<3;++i){float xyz[3]={float(i)*.25f-.25f,float(i==1)*.5f,0.f};xyz[plane/2]=direction*(1.f+float(i+1)*.125f);if(trial%8==0&&i==2)xyz[plane/2]=direction;for(auto*m:{&a,&b})vertex(*m,V+i*16,0xffffffff,xyz[0],xyz[1],xyz[2]);}
        auto ra=regs(V,I,0,0);set(ra,0x1c,1);auto rb=ra;
        check(render(fast,a,ra,3,3)==render(oracle,b,rb,3,3),"first-plane error parity");
        check(ra.vertex==rb.vertex&&a.vram_bytes()==b.vram_bytes(),"first-plane raster parity");++plane_cases;
    }
    check(fast.draw_work_stats().first_plane_rejections>0,"first-plane fast path coverage");
    std::cout<<"NM095 first-plane cases="<<plane_cases<<" rejected="<<fast.draw_work_stats().first_plane_rejections<<'\n';
    // A contiguous RAM stream that extends past RAM must fall back to the
    // original validation order; valid early vertices do not permit a write.
    for(auto*m:{&a,&b}){m->set_vram_access_observer(nullptr,nullptr);m->clear_vram_watch_ranges();}
    const unsigned end=GuestMemory::kPhysicalBase+a.size();for(auto*m:{&a,&b})vertex(*m,end-16,0xffffffff,0,0,0);
    auto ra=regs(end-16,I,0,0),rb=ra;const auto va=a.vram_bytes(),vb=b.vram_bytes();
    const auto fa=render(fast,a,ra,3,3),fb=render(oracle,b,rb,3,3);
    check(!fa.empty()&&fa==fb&&ra.vertex==end-16&&rb.vertex==end-16&&a.vram_bytes()==va&&b.vram_bytes()==vb,"invalid contiguous fault parity");
    std::cout<<"NM094 geometry cases="<<cases<<" observed_cases="<<observed_cases<<" observer_events="<<observed_events<<" invalid_span=exact\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
