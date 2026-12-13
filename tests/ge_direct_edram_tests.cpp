#include "psp_nativemaker/software_ge.hpp"
#include "psprecomp/sha256.hpp"
#include <bit>
#include <chrono>
#include <iostream>
#include <random>
#include <stdexcept>
#include <tuple>
#include <vector>
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned V=0x08809000,F=0x04000000,Z=0x04080000;
void check(bool x,const char*m){if(!x)throw std::runtime_error(m);}
void set(GeRegisters&r,unsigned op,unsigned v){r.command[op]=(op<<24)|v;}
GeRegisters regs(unsigned fmt,unsigned trial){GeRegisters r;r.vertex=V;set(r,0x12,0x80019c);set(r,0x9d,64);set(r,0xd2,fmt);set(r,0xd5,63|(63<<10));set(r,0x9e,Z&0x1fffff);set(r,0x9f,64);set(r,0xde,trial%8);if(trial&1)set(r,0x23,1);if(trial&2)set(r,0xe7,1);if(trial&4){set(r,0x21,1);set(r,0xdf,0x32);}if(trial&8){set(r,0x20,1);set(r,0xe2,0x712f);}if(trial&16){set(r,0x28,1);set(r,0xe6,trial%16);}if(trial&32&&fmt){set(r,0x24,1);set(r,0xdc,0xff0001);set(r,0xdd,0x020401);}if(trial&64){set(r,0xe8,0x0010ff);set(r,0xe9,0x7f);}return r;}
void vertices(GuestMemory&m,unsigned color,unsigned trial){for(unsigned i=0;i<4;++i){unsigned p=V+16*i;m.store32(p,color^(i*0x00114327u));m.store32(p+4,std::bit_cast<unsigned>(i&1?61.75f:1.25f));m.store32(p+8,std::bit_cast<unsigned>(i&2?62.5f:2.0f));m.store32(p+12,std::bit_cast<unsigned>(float(10000+trial*30+i*700)));}}
using Event=std::tuple<bool,unsigned,std::size_t>;
void observe(void*u,bool w,unsigned a,std::size_t n) noexcept {static_cast<std::vector<Event>*>(u)->emplace_back(w,a,n);}
}
int main(){try{
    GuestMemory a,b;SoftwareGe fast,reference(true,true,true,false);std::mt19937 rng(81);
    check(a.unobserved_vram_span(F,32)!=nullptr,"valid EDRAM span");check(a.unobserved_vram_span(0x041fffff,2)==nullptr,"mirror crossing rejected");check(a.unobserved_vram_span(0x08800000,4)==nullptr,"RAM rejected");check(a.unobserved_vram_span(F,0)==nullptr,"zero length rejected");
    std::vector<std::uint8_t> initial(64*64*4);unsigned cases=0;
    for(unsigned fmt=0;fmt<4;++fmt)for(unsigned trial=0;trial<128;++trial){
        for(auto &x:initial)x=static_cast<std::uint8_t>(rng());const auto color=rng();for(auto*m:{&a,&b}){m->copy_in(F,initial);m->copy_in(Z,initial);vertices(*m,color,trial);}
        auto ra=regs(fmt,trial),rb=ra;set(ra,0x50,trial&1);set(rb,0x50,trial&1);const auto prim=trial&2?4u:6u;if(prim==6){for(auto*m:{&a,&b})m->copy_in(V+16,std::span<const std::uint8_t>(m->bytes().data()+(V-GuestMemory::kPhysicalBase)+48,16));}fast.draw(a,ra,prim,prim==4?4:2);reference.draw(b,rb,prim,prim==4?4:2);
        check(ra.vertex==rb.vertex&&ra.index==rb.index,"stream parity");check(a.vram_bytes()==b.vram_bytes(),"EDRAM parity");++cases;
    }
    std::vector<Event> ea,eb;ea.reserve(30000);eb.reserve(30000);for(auto*m:{&a,&b})m->watch_vram_range(F,64*64*4);a.set_vram_access_observer(observe,&ea);b.set_vram_access_observer(observe,&eb);a.watch_vram_range(Z,64*64*2);b.watch_vram_range(Z,64*64*2);
    check(!a.unobserved_vram_span(F,32),"observer forces slow path");auto ra=regs(3,1),rb=ra;fast.draw(a,ra,4,4);reference.draw(b,rb,4,4);check(!ea.empty()&&ea==eb,"observer count, access size and order parity");check(a.vram_bytes()==b.vram_bytes(),"observed EDRAM parity");
    a.set_vram_access_observer(nullptr,nullptr);b.set_vram_access_observer(nullptr,nullptr);
    // Same input, independent software paths, three alternating paired runs.
    auto bench=[&](SoftwareGe&ge,GuestMemory&m){auto r=regs(3,1);set(r,0xde,1);auto start=std::chrono::steady_clock::now();for(unsigned i=0;i<400;++i){r.vertex=V;ge.draw(m,r,4,4);}return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();};
    for(unsigned i=0;i<3;++i){double f,r;if(i&1){f=bench(fast,a);r=bench(reference,b);}else{r=bench(reference,b);f=bench(fast,a);}std::cout<<"edram_pair reference_ms="<<r<<" direct_ms="<<f<<'\n';check(a.vram_bytes()==b.vram_bytes(),"benchmark EDRAM parity");}
    std::cout<<"EDRAM differential cases="<<cases<<" observer_events="<<ea.size()<<" exact parity\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
