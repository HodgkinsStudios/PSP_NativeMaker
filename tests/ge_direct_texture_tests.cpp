#include "psp_nativemaker/software_ge.hpp"
#include <array>
#include <chrono>
#include <iostream>
#include <random>
#include <stdexcept>
#include <tuple>
#include <vector>
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned V=0x08809000,F=0x04000000;
void check(bool x,const char*m){if(!x)throw std::runtime_error(m);}
void set(GeRegisters&r,unsigned op,unsigned v){r.command[op]=(op<<24)|v;}
GeRegisters regs(unsigned tex,unsigned fmt,unsigned flags,unsigned size=32){GeRegisters r;r.vertex=V;set(r,0x12,0x80011e);set(r,0x9d,64);set(r,0xd2,3);set(r,0xd5,63|(63<<10));set(r,0x1e,1);set(r,0xa0,tex&0xffffff);set(r,0xa8,((tex>>8)&0xf0000)|size);set(r,0xb8,0x0505);set(r,0xc3,fmt);set(r,0xc2,flags&1);set(r,0xc5,0xff03);set(r,0xc6,(flags&2)?0x101:0);set(r,0xc7,(flags&4)?0x101:0);set(r,0xc9,0x103);for(unsigned i=0;i<256;++i){r.palette[i*4]=i;r.palette[i*4+1]=i*17;r.palette[i*4+2]=255-i;r.palette[i*4+3]=i*23;}r.palette_loaded=1024;return r;}
void vertex(GuestMemory&m){for(unsigned i=0;i<4;++i){unsigned a=V+i*16;m.store16(a,(i&1)?48:0);m.store16(a+2,(i&2)?47:0);m.store32(a+4,0xffffffff);m.store16(a+8,(i&1)?62:1);m.store16(a+10,(i&2)?61:2);m.store16(a+12,0);}}
using Event=std::tuple<bool,unsigned,std::size_t>;
void observe(void*u,bool w,unsigned a,std::size_t n) noexcept {static_cast<std::vector<Event>*>(u)->emplace_back(w,a,n);}
}
int main(){try{
    GuestMemory a,b;SoftwareGe direct,reference(true,true,true,true,false,false,true,false);std::mt19937 rng(83);
    vertex(a);vertex(b);std::vector<std::uint8_t> pixels(32*32*4),initial(64*64*4);unsigned cases=0;
    constexpr std::array<unsigned,4> addresses={0x08810000,0x48810000,0x04100000,0x04300000};
    for(auto addr:addresses)for(unsigned fmt=0;fmt<8;++fmt)for(unsigned flags=0;flags<8;++flags){
        for(auto&x:pixels)x=static_cast<std::uint8_t>(rng());for(auto&x:initial)x=static_cast<std::uint8_t>(rng());
        for(auto*m:{&a,&b}){m->copy_in(addr,pixels);m->copy_in(F,initial);}
        auto ra=regs(addr,fmt,flags),rb=ra;direct.draw(a,ra,4,4);reference.draw(b,rb,4,4);check(a.vram_bytes()==b.vram_bytes(),"texture EDRAM parity");check(ra.vertex==rb.vertex&&ra.index==rb.index,"stream parity");++cases;
        // A subsequent guest write must be seen, not cached by the renderer.
        for(auto*m:{&a,&b})m->store32(addr,0x12345678u^flags);ra.vertex=rb.vertex=V;direct.draw(a,ra,4,4);reference.draw(b,rb,4,4);check(a.vram_bytes()==b.vram_bytes(),"live texture mutation parity");++cases;
    }
    // Feedback copies must match a non-aliasing reference with the identical
    // pre-draw texture. Use a mirrored target address and subsequent draw to
    // prove the snapshot is neither live during a draw nor retained across draws.
    for(unsigned fmt=0;fmt<8;++fmt)for(unsigned flags=0;flags<8;++flags){
        for(auto &x:initial)x=static_cast<std::uint8_t>(rng());
        for(auto *m:{&a,&b})m->copy_in(F,initial);
        auto ra=regs(0x04200000,fmt,flags),rb=regs(0x08810000,fmt,flags);
        for(unsigned pass=0;pass<2;++pass){
            std::vector<std::uint8_t> before(pixels.size());b.copy_out(F,before);b.copy_in(0x08810000,before);
            ra.vertex=rb.vertex=V;direct.draw(a,ra,4,4);reference.draw(b,rb,4,4);
            check(a.vram_bytes()==b.vram_bytes(),"feedback snapshot parity and refresh");++cases;
        }
    }
    {std::vector<std::uint8_t> shared(pixels.size());b.copy_out(0x08810000,shared);a.copy_in(0x08810000,shared);}
    std::vector<Event> ea,eb;ea.reserve(200000);eb.reserve(200000);a.set_vram_access_observer(observe,&ea);b.set_vram_access_observer(observe,&eb);for(auto*m:{&a,&b}){m->watch_vram_range(F,64*64*4);m->watch_vram_range(0x04100000,pixels.size());}
    auto ra=regs(0x04100000,5,3),rb=ra;direct.draw(a,ra,4,4);reference.draw(b,rb,4,4);check(!ea.empty()&&ea==eb,"observer parity");check(a.vram_bytes()==b.vram_bytes(),"observed EDRAM parity");a.set_vram_access_observer(nullptr,nullptr);b.set_vram_access_observer(nullptr,nullptr);
    auto bench=[&](SoftwareGe&ge,GuestMemory&m,unsigned addr){auto r=regs(addr,5,2);auto start=std::chrono::steady_clock::now();for(unsigned i=0;i<600;++i){r.vertex=V;ge.draw(m,r,4,4);}return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();};
    for(auto addr:{0x08810000u,0x04100000u})for(unsigned i=0;i<3;++i){double d,r;if(i&1){d=bench(direct,a,addr);r=bench(reference,b,addr);}else{r=bench(reference,b,addr);d=bench(direct,a,addr);}std::cout<<"texture_pair address="<<std::hex<<addr<<std::dec<<" reference_ms="<<r<<" direct_ms="<<d<<'\n';check(a.vram_bytes()==b.vram_bytes(),"benchmark parity");}
    std::cout<<"texture differential cases="<<cases<<" observer_events="<<ea.size()<<" exact parity\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
