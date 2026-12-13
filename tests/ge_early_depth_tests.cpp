#include "psp_nativemaker/software_ge.hpp"
#include <chrono>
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
GeRegisters regs(unsigned fmt,unsigned trial){GeRegisters r;r.vertex=V;set(r,0x12,0x80011e);set(r,0x9d,64);set(r,0xd2,fmt);set(r,0xd5,63|(63<<10));set(r,0x9e,Z&0x1fffff);set(r,0x9f,64);set(r,0x23,1);set(r,0xde,trial%8);set(r,0x1e,1);set(r,0xa0,T&0xffffff);set(r,0xa8,0x80000|32);set(r,0xb8,0x0505);set(r,0xc3,5);set(r,0xc5,0xff03);set(r,0xc6,trial&8?0x101:0);set(r,0xc9,0x100);set(r,0x50,trial&1);for(unsigned i=0;i<1024;++i)r.palette[i]=static_cast<std::uint8_t>(i*37+17);r.palette_loaded=1024;
if(trial&16)set(r,0xe7,1);if(trial&32){set(r,0x22,1);set(r,0xdb,0xff8016&0xffff07);}if(trial&64){set(r,0x21,1);set(r,0xdf,0x32);}if(trial&128&&fmt){set(r,0x24,1);set(r,0xdc,0xff0001);set(r,0xdd,0x020401);}if(trial&256){set(r,0xe8,0x100000);set(r,0x20,1);set(r,0xe2,0x1234);}return r;}
void vertices(GuestMemory&m){for(unsigned i=0;i<4;++i){auto a=V+i*16;m.store16(a,(i&1)?31:0);m.store16(a+2,(i&2)?31:0);m.store32(a+4,0xffa5b7c8u^(i*0x123456));m.store16(a+8,(i&1)?62:1);m.store16(a+10,(i&2)?61:2);m.store16(a+12,20000+i*1000);}}
using Event=std::tuple<bool,unsigned,std::size_t>;
void observe(void*u,bool w,unsigned a,std::size_t n) noexcept{static_cast<std::vector<Event>*>(u)->emplace_back(w,a,n);}
}
int main(){try{GuestMemory a,b;SoftwareGe fast(true,true,true,true,true,true),ref(true,true,true,true,true,false,false);std::mt19937 rng(85);std::vector<std::uint8_t> initial(64*64*4),depth(64*64*2),texture(1024);vertices(a);vertices(b);unsigned cases=0;
for(unsigned fmt=0;fmt<4;++fmt)for(unsigned trial=0;trial<512;++trial){for(auto&v:initial)v=rng();for(auto&v:depth)v=rng();for(auto&v:texture)v=rng();for(auto*m:{&a,&b}){m->copy_in(F,initial);m->copy_in(Z,depth);m->copy_in(T,texture);}auto ra=regs(fmt,trial),rb=ra;fast.draw(a,ra,4,4);ref.draw(b,rb,4,4);check(a.vram_bytes()==b.vram_bytes(),"depth/color parity");check(ra.vertex==rb.vertex&&ra.index==rb.index,"stream parity");++cases;}
// A fully rejected draw must still fail before any writes on an unloaded CLUT.
for(auto*ge:{&fast,&ref}){auto r=regs(3,0);r.palette_loaded=0;auto old=a.vram_bytes();bool failed=false;try{ge->draw(a,r,4,4);}catch(const std::runtime_error&){failed=true;}check(failed&&a.vram_bytes()==old&&r.vertex==V,"rejected draw preflight");}
std::vector<Event> ea,eb;ea.reserve(100000);eb.reserve(100000);for(auto*m:{&a,&b}){m->watch_vram_range(F,initial.size());m->watch_vram_range(Z,depth.size());}a.set_vram_access_observer(observe,&ea);b.set_vram_access_observer(observe,&eb);auto ra=regs(3,12),rb=ra;fast.draw(a,ra,4,4);ref.draw(b,rb,4,4);check(!ea.empty()&&ea==eb&&a.vram_bytes()==b.vram_bytes(),"observed access parity");a.set_vram_access_observer(nullptr,nullptr);b.set_vram_access_observer(nullptr,nullptr);
// No alpha or stencil side effects; all depth fragments fail in reject case.
for(auto*m:{&a,&b})m->zero(Z,depth.size());auto bench=[&](SoftwareGe&g,GuestMemory&m,unsigned fn){auto r=regs(3,8|fn);set(r,0xe7,1);auto start=std::chrono::steady_clock::now();for(unsigned i=0;i<500;++i){r.vertex=V;g.draw(m,r,4,4);}return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();};
for(unsigned mode=0;mode<4;++mode){unsigned fn=mode==3?1u:4u;for(auto*m:{&a,&b}){for(unsigned i=0;i<64*64;++i)m->store16(Z+i*2,mode==0?0:mode==1?65535:mode==2?(i%2?65535:0):0);}for(unsigned i=0;i<3;++i){double f,r;if(i&1){f=bench(fast,a,fn);r=bench(ref,b,fn);}else{r=bench(ref,b,fn);f=bench(fast,a,fn);}check(a.vram_bytes()==b.vram_bytes(),"bench parity");std::cout<<"depth_pair mode="<<mode<<" func="<<fn<<" reference_ms="<<r<<" candidate_ms="<<f<<'\n';}}std::cout<<"depth differential cases="<<cases<<" observer_events="<<ea.size()<<" exact parity\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
