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
int main(){try{GuestMemory a,b;SoftwareGe gpu,ref;try{gpu.enable_gl_compute(0);}catch(const GlUnavailable&e){std::cerr<<"GL unavailable: "<<e.what()<<'\n';return 77;}std::mt19937 rng(86);std::vector<std::uint8_t> initial(64*64*4),depth(64*64*2),texture(32*32*4);unsigned cases=0;
for(unsigned fmt=0;fmt<4;++fmt)for(unsigned trial=0;trial<256;++trial){unsigned n=trial*67;for(auto&v:initial)v=rng();for(auto&v:depth)v=rng();for(auto&v:texture)v=rng();for(auto*m:{&a,&b}){vertices(*m,n);m->copy_in(F,initial);m->copy_in(Z,depth);m->copy_in(T,texture);}auto ra=regs(fmt,n),rb=ra;gpu.draw(a,ra,4,4);ref.draw(b,rb,4,4);if(a.vram_bytes()!=b.vram_bytes()){std::cerr<<"mismatch format="<<fmt<<" trial="<<n<<'\n';for(unsigned j=0;j<GuestMemory::kVramSize;++j)if(a.vram_bytes()[j]!=b.vram_bytes()[j]){std::cerr<<"first offset="<<j<<" gpu="<<unsigned(a.vram_bytes()[j])<<" ref="<<unsigned(b.vram_bytes()[j])<<'\n';break;}return 1;}check(ra.vertex==rb.vertex&&ra.index==rb.index,"stream parity");++cases;}
check(gpu.gl_stats().draws==cases,"must actually dispatch GPU path");
// Consecutive draws see CPU modifications to color, depth, and texture bytes.
for(unsigned i=0;i<16;++i){for(auto*m:{&a,&b}){m->store32(F+i*4,i*0x12345);m->store16(Z+i*2,65535);m->store32(T+i*4,i*0x87234);}auto ra=regs(3,8+i),rb=ra;gpu.draw(a,ra,4,4);ref.draw(b,rb,4,4);check(a.vram_bytes()==b.vram_bytes(),"live memory parity");}
// Real mipmapped draws: all reference modes and filter combinations, distinct
// per-level dimensions/bytes and CLUT interpretations. Texture changes between
// draws include CPU raw-pointer writes; GPU buffer reuse must not hide them.
unsigned mip_cases=0;std::vector<std::uint8_t> mip(8192);
for(unsigned fmt=0;fmt<4;++fmt)for(unsigned trial=0;trial<128;++trial){
    for(auto&v:initial)v=rng();for(auto&v:depth)v=rng();for(auto&v:mip)v=rng();
    unsigned n=trial*67,tf=trial%11;
    for(auto*m:{&a,&b}){vertices(*m,n);m->copy_in(F,initial);m->copy_in(Z,depth);m->copy_in(T,mip);for(unsigned i=0;i<4;++i){auto addr=V+i*16;m->store16(addr,(i&1)?(4+trial%96):0);m->store16(addr+2,(i&2)?(5+trial%112):0);}}
    auto ra=regs(fmt,n);set(ra,0x1e,1);set(ra,0xc3,tf);set(ra,0xc2,0x20000);set(ra,0xc6,4+(trial%4)|((trial/4&1)<<8));set(ra,0xc8,(trial/8%4)|((unsigned((trial*13)%97-48)&255)<<16));set(ra,0xd0,std::bit_cast<unsigned>(float(0.125+trial%16*0.25))>>8);
    set(ra,0xa1,(T+4096)&0xffffff);set(ra,0xa9,0x80000|32);set(ra,0xb9,0x0404);set(ra,0xa2,(T+6144)&0xffffff);set(ra,0xaa,0x80000|16);set(ra,0xba,0x0303);
    auto rb=ra;auto before=gpu.gl_stats().draws;gpu.draw(a,ra,4,4);ref.draw(b,rb,4,4);check(gpu.gl_stats().draws==before+1,"mip must dispatch");
    if(a.vram_bytes()!=b.vram_bytes()){std::cerr<<"mip mismatch fmt="<<fmt<<" trial="<<trial<<" tf="<<tf<<'\n';for(unsigned j=0;j<GuestMemory::kVramSize;++j)if(a.vram_bytes()[j]!=b.vram_bytes()[j]){std::cerr<<"first offset="<<j<<" gpu="<<unsigned(a.vram_bytes()[j])<<" ref="<<unsigned(b.vram_bytes()[j])<<'\n';break;}return 1;}++mip_cases;
}
// Perspective varying reciprocal W (and non-shared CLUT4 mip banks).
// Distinct levels, mixed filters and both derivative/slope LOD modes.
unsigned perspective_cases=0;
for(unsigned trial=0;trial<256;++trial){
    auto ra=regs(3,trial*67);set(ra,0x12,0x19f);set(ra,0x1e,1);set(ra,0x23,1);set(ra,0xde,1);set(ra,0xc3,trial&1?4:3);set(ra,0xc2,0x20100);set(ra,0xc5,0x0f03);set(ra,0xc6,4+(trial%4)|((trial/4&1)<<8));set(ra,0xc8,(trial/8%4)|((unsigned((trial*17)%81-40)&255)<<16));set(ra,0xd0,std::bit_cast<unsigned>(float(0.125+trial%20*0.5))>>8);
    set(ra,0xa1,(T+4096)&0xffffff);set(ra,0xa9,0x80000|32);set(ra,0xb9,0x0404);set(ra,0xa2,(T+6144)&0xffffff);set(ra,0xaa,0x80000|16);set(ra,0xba,0x0303);
    ra.world.values=ra.view.values={1,0,0,0,1,0,0,0,1,0,0,0};ra.world.written=ra.view.written=0xfff;ra.projection.values={1,0,0,0,0,1,0,0,0,0,0,1,0,0,0,0};ra.projection.written=0xffff;
    for(auto [op,value]:std::array<std::pair<unsigned,float>,6>{{{0x42,30},{0x43,30},{0x44,100},{0x45,32},{0x46,32},{0x47,200}}})set(ra,op,std::bit_cast<unsigned>(value)>>8);
    for(auto&v:initial)v=rng();for(auto&v:depth)v=rng();for(auto&v:mip)v=rng();
    for(auto*m:{&a,&b}){m->copy_in(F,initial);m->copy_in(Z,depth);m->copy_in(T,mip);for(unsigned i=0;i<4;++i){auto addr=V+i*24;float z=0.5f+float((trial*7+i*11)%31)/16.f;float u=(i&1)?float(1+trial%8)/4.f:0.0f,v=(i&2)?float(2+trial%13)/4.f:0.0f;m->store32(addr,std::bit_cast<unsigned>(u));m->store32(addr+4,std::bit_cast<unsigned>(v));m->store32(addr+8,0xffe3b5c7u^(trial*0x2131)^(i*0x23117));m->store32(addr+12,std::bit_cast<unsigned>((i&1?0.8f:-0.8f)*z));m->store32(addr+16,std::bit_cast<unsigned>((i&2?0.8f:-0.8f)*z));m->store32(addr+20,std::bit_cast<unsigned>(z));}}
    auto rb=ra;auto before=gpu.gl_stats().draws;gpu.draw(a,ra,4,4);ref.draw(b,rb,4,4);check(gpu.gl_stats().draws==before+1,"perspective must dispatch");
    if(a.vram_bytes()!=b.vram_bytes()){std::cerr<<"perspective mip mismatch trial="<<trial<<'\n';for(unsigned j=0;j<GuestMemory::kVramSize;++j)if(a.vram_bytes()[j]!=b.vram_bytes()[j]){std::cerr<<"first offset="<<j<<" gpu="<<unsigned(a.vram_bytes()[j])<<" ref="<<unsigned(b.vram_bytes()[j])<<'\n';break;}return 1;}++perspective_cases;
}
vertices(a,0);vertices(b,0);
// Repeat identical draws and mutate each kind of staging input. The reference
// must remain byte-exact; matching snapshots are the only upload bypass.
a.clear_vram_watch_ranges();b.clear_vram_watch_ranges();auto reused=gpu.gl_stats().reused_bytes;
for(unsigned i=0;i<12;++i){auto ra=regs(3,9),rb=ra;set(ra,0xe7,1);rb=ra;if(i==3||i==5||i==7){for(auto*m:{&a,&b}){auto addr=i==3?F:i==5?Z:T;auto*ptr=m->raw_pointer(addr,1);check(ptr!=nullptr,"raw pointer mutation");*ptr^=0xff;}}gpu.draw(a,ra,4,4);ref.draw(b,rb,4,4);check(a.vram_bytes()==b.vram_bytes(),"staging live mutation parity");}
check(gpu.gl_stats().reused_bytes>reused,"actual staging reuse");
// Observed spans must retain exact software behavior.
for(auto*m:{&a,&b}){m->watch_vram_range(F,initial.size());m->watch_vram_range(Z,depth.size());}std::vector<Event> ea,eb;ea.reserve(100000);eb.reserve(100000);a.set_vram_access_observer(observe,&ea);b.set_vram_access_observer(observe,&eb);auto ra=regs(3,5),rb=ra;gpu.draw(a,ra,4,4);ref.draw(b,rb,4,4);check(!ea.empty()&&ea==eb&&a.vram_bytes()==b.vram_bytes(),"observer parity");a.set_vram_access_observer(nullptr,nullptr);b.set_vram_access_observer(nullptr,nullptr);ra=regs(3,5);set(ra,0xc6,0x100);rb=ra;gpu.draw(a,ra,4,4);ref.draw(b,rb,4,4);check(a.vram_bytes()==b.vram_bytes(),"single-level filter parity");check(gpu.gl_stats().fallbacks==1,"fallback count");
// Compare synchronous transfer cost separately from correctness.
for(auto*m:{&a,&b})m->zero(Z,depth.size());auto bench=[&](SoftwareGe&g,GuestMemory&m){auto r=regs(3,9);set(r,0xe7,1);auto start=std::chrono::steady_clock::now();for(unsigned i=0;i<100;++i){r.vertex=V;g.draw(m,r,4,4);}return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();};for(unsigned i=0;i<3;++i){double x,y;if(i&1){y=bench(gpu,a);x=bench(ref,b);}else{x=bench(ref,b);y=bench(gpu,a);}check(a.vram_bytes()==b.vram_bytes(),"bench parity");std::cout<<"GL pair reference_ms="<<x<<" gpu_ms="<<y<<'\n';}
std::cout<<"GL exact cases="<<cases<<" mip="<<mip_cases<<" perspective="<<perspective_cases<<" live=28 observer_events="<<ea.size()<<" fallback=1\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
