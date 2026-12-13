#include "psp_nativemaker/software_ge.hpp"
#include <chrono>
#include <bit>
#include <iostream>
#include <random>
#include <stdexcept>
#include <tuple>
#include <vector>
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned V=0x08809000,F=0x04000000,Z=0x04080000,T=0x08810000;
void check(bool ok,const char *msg){if(!ok)throw std::runtime_error(msg);}
void set(GeRegisters&r,unsigned op,unsigned v){r.command[op]=(op<<24)|v;}
GeRegisters regs(unsigned fmt,unsigned trial){GeRegisters r;r.vertex=V;set(r,0x12,0x80011e);set(r,0x9d,64);set(r,0xd2,fmt);set(r,0xd5,63|(63<<10));set(r,0x9e,Z&0x1fffff);set(r,0x9f,64);set(r,0x23,1);set(r,0xde,trial%8);set(r,0x1e,!(trial&256));set(r,0xa0,T&0xffffff);set(r,0xa8,0x80000|32);set(r,0xb8,0x0505);set(r,0xc3,(trial&128)?5:3);set(r,0xc5,0xff03);set(r,0xc6,trial&8?0x101:0);set(r,0xc9,0x100|((trial/16)%5));set(r,0x50,trial&1);set(r,0xc7,trial&16?0x101:0);set(r,0xca,0x867254);for(unsigned i=0;i<1024;++i)r.palette[i]=static_cast<std::uint8_t>(i*37+17);r.palette_loaded=1024;
if(trial&16)set(r,0xe7,1);if(trial&32){set(r,0x22,1);set(r,0xdb,0xff8006);}if(trial&64){set(r,0x27,1);set(r,0xd8,3);set(r,0xd9,0x13);set(r,0xda,0x1f);}if(trial&512)set(r,0xe8,0x104020);if(trial&1024){set(r,0x21,1);set(r,0xdf,((trial/7)%6<<8)|((trial/11)%11<<4)|((trial/13)%11));set(r,0xe0,0x82e947);set(r,0xe1,0xc89010);}if(trial&2048&&fmt){set(r,0x24,1);set(r,0xdc,0xff3500|(trial%8));set(r,0xdd,((trial/7)%6<<16)|((trial/11)%6<<8)|((trial/13)%6));}if(trial&4096){set(r,0x20,1);set(r,0xe2,0x18f7);set(r,0xe3,0x5623);set(r,0xe4,0xfe89);set(r,0xe5,0x1248);}if(trial&8192){set(r,0x28,1);set(r,0xe6,(trial/19)%16);}return r;}
void vertices(GuestMemory&m,unsigned trial){for(unsigned i=0;i<4;++i){auto a=V+i*16;m.store16(a,(i&1)?31:0);m.store16(a+2,(i&2)?31:0);m.store32(a+4,0xffa5b7c8u^(i*0x123456)^(trial*0x10203));m.store16(a+8,(i&1)?62:1);m.store16(a+10,(i&2)?61:2);m.store16(a+12,20000+i*1000+trial%17);}}
using Event=std::tuple<bool,unsigned,std::size_t>;
void observe(void*u,bool w,unsigned a,std::size_t n) noexcept{static_cast<std::vector<Event>*>(u)->emplace_back(w,a,n);}
}
int main(int argc,char**argv){try{
    bool gl=argc>1&&std::string(argv[1])=="--gl";
    GuestMemory a,b;SoftwareGe candidate,ref(true,true,true,false,false,false);
    if(gl)try{candidate.enable_gl_compute(0);}catch(const GlUnavailable&e){std::cerr<<e.what()<<'\n';return 77;}
    std::mt19937 rng(90);std::vector<std::uint8_t> initial(64*64*4),depth(64*64*2),texture(8192);
    auto reset=[&]{for(auto&v:initial)v=rng();for(auto&v:depth)v=rng();for(auto&v:texture)v=rng();for(auto*m:{&a,&b}){m->copy_in(F,initial);m->copy_in(Z,depth);m->copy_in(T,texture);}};
    auto endpoints=[&](unsigned trial){for(auto*m:{&a,&b})for(unsigned i=0;i<4;++i){unsigned addr=V+i*16;bool end=(i&1)^(trial&1),yend=end^bool(trial&2);m->store16(addr,end?31+trial%19:0);m->store16(addr+2,yend?31+trial%11:0);m->store32(addr+4,0x81627493u^(trial*0x12351)^(i*0x2317));m->store16(addr+8,end?60-i/2*9:1+i/2*4);m->store16(addr+10,yend?61-i/2*10:2+i/2*4);m->store16(addr+12,20000+i*3000+trial);}};
    unsigned cases=0;
    for(unsigned fmt=0;fmt<4;++fmt)for(unsigned trial=0;trial<128;++trial){reset();endpoints(trial);auto r=regs(fmt,trial*67),q=r;
        if(gl){set(r,0x1e,1);set(r,0xc3,trial%11);set(r,0xc2,0x20000);set(r,0xc6,4+trial%4|((trial/4&1)<<8));set(r,0xc8,(trial/8%4)|((unsigned((trial*13)%97-48)&255)<<16));set(r,0xd0,std::bit_cast<unsigned>(float(0.125+trial%16*0.25))>>8);set(r,0xa1,(T+4096)&0xffffff);set(r,0xa9,0x80000|32);set(r,0xb9,0x0404);set(r,0xa2,(T+6144)&0xffffff);set(r,0xaa,0x80000|16);set(r,0xba,0x0303);}
        else {set(r,0xd3,1|((trial&7)<<8));set(r,0x20,0);set(r,0xe8,(trial*0x10101)&0xffffff);set(r,0xe9,trial*3&255);}
        q=r;auto before=candidate.gl_stats().sprite_draws;candidate.draw(a,r,6,4);ref.draw(b,q,6,4);
        if(a.vram_bytes()!=b.vram_bytes()){std::cerr<<"sprite mismatch fmt="<<fmt<<" trial="<<trial<<'\n';for(unsigned j=0;j<GuestMemory::kVramSize;++j)if(a.vram_bytes()[j]!=b.vram_bytes()[j]){std::cerr<<"first offset="<<j<<" gpu="<<unsigned(a.vram_bytes()[j])<<" ref="<<unsigned(b.vram_bytes()[j])<<'\n';break;}return 1;}check(r.vertex==q.vertex,"stream advance");if(gl)check(candidate.gl_stats().sprite_draws==before+1,"sprite must dispatch");++cases;
    }
    unsigned projective=0;
    if(gl)for(unsigned trial=0;trial<64;++trial){reset();auto r=regs(3,trial*67);set(r,0x12,0x19f);set(r,0x1e,1);set(r,0xc0,0x101);set(r,0xc3,3);set(r,0xc6,trial&4?0x101:0);set(r,0xc7,0x101);
        r.world.values=r.view.values={1,0,0,0,1,0,0,0,1,0,0,0};r.world.written=r.view.written=0xfff;r.projection.values={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};r.projection.written=0xffff;
        r.texture_matrix.values={1.25f,0,1,0,1,0,0,0,0,0.25f,0.25f,1};r.texture_matrix.written=0xfff;
        for(auto [op,value]:std::array<std::pair<unsigned,float>,6>{{{0x42,30},{0x43,30},{0x44,100},{0x45,32},{0x46,32},{0x47,200}}})set(r,op,std::bit_cast<unsigned>(value)>>8);
        for(auto*m:{&a,&b})for(unsigned i=0;i<2;++i){auto addr=V+i*24;bool e=i^(trial&1),rot=trial&2;float v0=e?1.0f:0.0f;float x=e?0.9f:-0.9f,y=(e^rot)?0.8f:-0.8f;m->store32(addr,std::bit_cast<unsigned>(v0));m->store32(addr+4,std::bit_cast<unsigned>(v0));m->store32(addr+8,0xffe3b5c7u^(trial*0x2131));m->store32(addr+12,std::bit_cast<unsigned>(x));m->store32(addr+16,std::bit_cast<unsigned>(y));m->store32(addr+20,0);}
        auto q=r;auto before=candidate.gl_stats().sprite_draws;candidate.draw(a,r,6,2);ref.draw(b,q,6,2);check(candidate.gl_stats().sprite_draws==before+1,"projective sprite must dispatch");check(a.vram_bytes()==b.vram_bytes(),"projective sprite exact parity");++projective;
    }
    reset();endpoints(7);std::vector<Event> ea,eb;for(auto*m:{&a,&b}){m->watch_vram_range(F,initial.size());m->watch_vram_range(Z,depth.size());}a.set_vram_access_observer(observe,&ea);b.set_vram_access_observer(observe,&eb);auto r=regs(3,17);if(!gl)set(r,0xd3,0x701);auto q=r;auto before=candidate.gl_stats().sprite_draws;candidate.draw(a,r,6,4);ref.draw(b,q,6,4);check(a.vram_bytes()==b.vram_bytes()&&ea==eb&&!ea.empty()&&candidate.gl_stats().sprite_draws==before,"observer fallback");
    std::cout<<"sprite exact cases="<<cases<<" projective="<<projective<<" observer_events="<<ea.size()<<" GL="<<gl<<'\n';return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
