// Sparse ordered strips: the compact tile path must match the original
// software renderer, including overlapping primitives and partial edge tiles.
#include "psp_nativemaker/software_ge.hpp"
#include <iostream>
#include <stdexcept>
#include <random>
#include <chrono>
#include <tuple>
#include <vector>
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned V=0x08809000,F=0x04000000,Z=0x04080000,T=0x08810000;
void require(bool x,const char*m){if(!x)throw std::runtime_error(m);}
void set(GeRegisters&r,unsigned op,unsigned v){r.command[op]=(op<<24)|v;}
GeRegisters regs(unsigned fmt,unsigned trial){GeRegisters r;r.vertex=V;set(r,0x12,0x80011e);set(r,0x9d,256);set(r,0xd2,fmt);set(r,0xd5,250|(248<<10));set(r,0x9e,Z&0x1fffff);set(r,0x9f,256);set(r,0x23,1);set(r,0xde,trial%8);set(r,0x1e,1);set(r,0xa0,T&0xffffff);set(r,0xa8,0x80000|32);set(r,0xb8,0x0505);set(r,0xc3,3);set(r,0xc9,0x100|(trial%5));set(r,0x50,trial&1);set(r,0xc6,trial&2?0x101:0);set(r,0x21,1);set(r,0xdf,0x32);if(trial&4)set(r,0xe7,1);if(trial&8){set(r,0x20,1);set(r,0xe2,0x18f7);set(r,0xe3,0x5623);set(r,0xe4,0xfe89);set(r,0xe5,0x1248);}if(trial&16){set(r,0xc2,0x10000);set(r,0xc6,0x107);set(r,0xa1,(T+4096)&0xffffff);set(r,0xa9,0x80000|16);set(r,0xb9,0x0404);}if(fmt&&trial&32){set(r,0x24,1);set(r,0xdc,0xff3500|1);set(r,0xdd,0x040201);}return r;}
void init(GuestMemory&m,unsigned trial){for(unsigned i=0;i<1280;++i)m.store32(T+i*4,0xff000000|(i*0x35121u+trial*0x14267u)&0xffffff);for(unsigned draw=0;draw<12;++draw)for(unsigned i=0;i<4;++i){auto a=V+(draw*4+i)*16;const unsigned k=draw%6;const unsigned x=k%3*103+1+(draw/6)*3,y=k/3*208+2+(draw/6)*3;m.store16(a,(i&1)?31:0);m.store16(a+2,(i&2)?31:0);m.store32(a+4,0x8055aaccu^(draw*0x313131)^(i*0x371913)^(trial*0x149531));m.store16(a+8,x+((i&1)?31:0));m.store16(a+10,y+((i&2)?31:0));m.store16(a+12,20000-draw*100+i*trial);}
for(unsigned i=0;i<256*256;++i){m.store32(F+i*4,0x80000000|(i*0x31721u+trial*0x4321u)&0xffffff);m.store16(Z+i*2,(trial&64)?65535:(i*17+trial*239)&65535);}}
using Event=std::tuple<bool,unsigned,std::size_t>;
void observe(void*u,bool w,unsigned a,std::size_t n)noexcept{static_cast<std::vector<Event>*>(u)->emplace_back(w,a,n);}
void draw(SoftwareGe&g,GuestMemory&m,GeRegisters&r,bool batch){if(batch)g.begin_batch();for(unsigned i=0;i<12;++i)g.draw(m,r,4,4);if(batch)g.end_batch();}
}
int main(){try{
// Direct API negative checks: malformed tile metadata must be rejected
// before dispatch and must not mutate the staged framebuffer/depth.
try{GlComputeRaster gl;std::array<std::uint32_t,80> p{};p[2]=16;p[3]=8;p[4]=2;p[6]=3;p[74]=2;
    std::array<double,84> v{};std::vector<std::uint32_t> c(128,0x12345678),d(128,0x1234);const std::vector<std::uint32_t> tex{0},good{0,0,8,1,8,0,9,1,0,1};
    const auto c0=c,d0=d;unsigned rejected=0;
    auto bad=[&](std::vector<std::uint32_t> data){auto before=gl.stats().draws;try{gl.run(p,v,c,d,tex,data);throw std::runtime_error("accepted malformed tiles");}catch(const std::invalid_argument&){++rejected;}require(gl.stats().draws==before&&c==c0&&d==d0,"invalid tile staging mutation");};
    for(auto [index,value]:std::array<std::pair<unsigned,unsigned>,7>{{{0,1},{1,8},{2,7},{3,0},{4,0},{6,100},{9,2}}}){auto x=good;x[index]=value;bad(x);}auto extra=good;extra.push_back(0);bad(extra);auto short_list=good;short_list.pop_back();bad(short_list);
    gl.run(p,v,c,d,tex,good);require(gl.stats().draws==1&&c==c0&&d==d0,"valid degenerate tile API");std::cout<<"tile bounds rejected="<<rejected<<" valid=1\n";
    // A multi-state transaction has its own bounded state blocks and ordered
    // primitive indices. Reject malformed input before any GPU writes.
    auto mp=p;mp[75]=2;std::vector<std::uint32_t> states(162);states[6]=states[86]=3;states[160]=0;states[161]=1;
    unsigned multi_rejected=0;
    auto bad_multi=[&](std::array<std::uint32_t,80> header,std::vector<std::uint32_t> st){auto before=gl.stats().draws;try{gl.run(header,v,c,d,tex,good,GlComputeRaster::TargetMode::Immediate,st);throw std::runtime_error("accepted malformed multi-state metadata");}catch(const std::invalid_argument&){++multi_rejected;}require(gl.stats().draws==before&&c==c0&&d==d0,"invalid multi-state staging mutation");};
    auto malformed=states;malformed.pop_back();bad_multi(mp,malformed);malformed=states;malformed[161]=2;bad_multi(mp,malformed);malformed=states;malformed[160]=1;malformed[161]=0;bad_multi(mp,malformed);malformed=states;malformed[86]=2;bad_multi(mp,malformed);malformed=states;malformed[9]=1;bad_multi(mp,malformed);malformed=states;malformed[50]=9;bad_multi(mp,malformed);auto header=mp;header[75]=17;bad_multi(header,states);header=mp;header[75]=0;bad_multi(header,states);malformed=states;malformed[79]=2;bad_multi(mp,malformed);malformed=states;malformed[79]=1;malformed[78]=1025|(8u<<16);bad_multi(mp,malformed);malformed=states;malformed[79]=1;malformed[77]=8;malformed[78]=8|(8u<<16);bad_multi(mp,malformed);
    gl.run(mp,v,c,d,tex,good,GlComputeRaster::TargetMode::Immediate,states);require(gl.stats().draws==2&&gl.stats().multistate_draws==1&&c==c0&&d==d0,"valid degenerate multi-state API");std::cout<<"multi-state bounds rejected="<<multi_rejected<<" valid=1\n";

}catch(const GlUnavailable&e){std::cerr<<e.what()<<'\n';return 77;}
GuestMemory a,b;SoftwareGe gpu,ref;try{gpu.enable_gl_compute(0,true);}catch(const GlUnavailable&e){std::cerr<<e.what()<<'\n';return 77;}unsigned cases=0;for(unsigned fmt=0;fmt<4;++fmt)for(unsigned trial=0;trial<80;++trial){init(a,trial);init(b,trial);auto ra=regs(fmt,trial),rb=ra;auto before=gpu.gl_stats();draw(gpu,a,ra,true);draw(ref,b,rb,false);auto after=gpu.gl_stats();require(after.tiled_draws==before.tiled_draws+1,"must dispatch compact tiles");require(a.vram_bytes()==b.vram_bytes()&&ra.vertex==rb.vertex,"sparse tile parity");++cases;}auto st=gpu.gl_stats();require(st.tile_candidate_tests<st.rectangle_candidate_tests/4,"expected reduced tile tests");std::cout<<"sparse tile exact cases="<<cases<<" dispatches="<<st.tiled_draws<<" slots="<<st.tiled_pixels<<" candidate_tests="<<st.tile_candidate_tests<<" rectangle_tests="<<st.rectangle_candidate_tests<<" readback="<<st.download_bytes<<'\n';
// New event sees direct guest writes; no target residency crosses it.
for(auto*m:{&a,&b}){m->store32(F+257*4,0xdeadbeef);m->store16(Z+257*2,5);m->store32(T,0x10203040);}auto ra=regs(3,64),rb=ra;draw(gpu,a,ra,true);draw(ref,b,rb,false);require(a.vram_bytes()==b.vram_bytes(),"live tile update parity");
// A watched target must use the synchronous software oracle.
std::vector<Event> ea,eb;ea.reserve(200000);eb.reserve(200000);for(auto*m:{&a,&b})m->watch_vram_range(F,256*256*4);a.set_vram_access_observer(observe,&ea);b.set_vram_access_observer(observe,&eb);auto prev=gpu.gl_stats().tiled_draws;ra=regs(3,65);rb=ra;draw(gpu,a,ra,true);draw(ref,b,rb,false);require(gpu.gl_stats().tiled_draws==prev&&a.vram_bytes()==b.vram_bytes()&&!ea.empty()&&ea==eb,"watched tile fallback");a.set_vram_access_observer(nullptr,nullptr);b.set_vram_access_observer(nullptr,nullptr);std::cout<<"live=1 observer_events="<<ea.size()<<"\n";
// Queued batches can safely own exact decoded RAM texture data even when
// later preflight replaces cache slots. The first small draw bypasses, the
// second compatible draw adopts an immutable allocation.
a.clear_vram_watch_ranges();b.clear_vram_watch_ranges();gpu.enable_texture_cache();
for(auto*m:{&a,&b}){init(*m,64);for(unsigned i=0;i<4;++i){auto v=V+i*16;m->store16(v+8,1+(i&1?3:0));m->store16(v+10,2+(i&2?3:0));}for(unsigned t=0;t<20;++t)for(unsigned i=0;i<1024;++i)m->store32(T+t*8192+i*4,0xff000000u|((i*317+t*431)&0xffffff));}
ra=regs(3,64);rb=ra;gpu.begin_batch();for(unsigned i=0;i<2;++i){gpu.draw(a,ra,4,4);ref.draw(b,rb,4,4);}gpu.end_batch();require(a.vram_bytes()==b.vram_bytes()&&gpu.texture_cache_stats().batch_adopted==1,"batch decoded adoption parity");
gpu.begin_batch();for(unsigned t=0;t<20;++t){ra=regs(3,64);ra.vertex=V+64;set(ra,0xa0,(T+t*8192)&0xffffff);rb=ra;gpu.draw(a,ra,4,4);ref.draw(b,rb,4,4);}gpu.end_batch();require(a.vram_bytes()==b.vram_bytes()&&gpu.texture_cache_stats().batch_retained>=20,"batch decoded eviction parity");
for(auto*m:{&a,&b})m->store32(T+19*8192,0xff123456);ra=regs(3,64);ra.vertex=V+64;set(ra,0xa0,(T+19*8192)&0xffffff);rb=ra;gpu.begin_batch();gpu.draw(a,ra,4,4);gpu.end_batch();ref.draw(b,rb,4,4);require(a.vram_bytes()==b.vram_bytes(),"batch cache live write parity");
// Exercise changing CLUT bytes and format with identical texture address.
// A palette owner remains valid while a second register snapshot is decoded.
for(auto*m:{&a,&b}){init(*m,64);for(unsigned i=0;i<1024;++i)m->store8(T+i,i&255);}
for(unsigned trial=0;trial<32;++trial){
    ra=regs(3,64);set(ra,0xc3,5);set(ra,0xc5,0xff00|(trial/8));ra.palette_loaded=1024;for(unsigned j=0;j<1024;++j)ra.palette[j]=static_cast<std::uint8_t>(j*17+(trial/4)*13);rb=ra;
    gpu.begin_batch();for(unsigned i=0;i<12;++i){if(i==6&&trial&1){ra.palette[12]^=0x7f;rb.palette[12]^=0x7f;}gpu.draw(a,ra,4,4);ref.draw(b,rb,4,4);}gpu.end_batch();require(a.vram_bytes()==b.vram_bytes(),"palette snapshot batch parity");
}
require(gpu.texture_cache_stats().palette_hits>300&&gpu.texture_cache_stats().palette_misses>1,"palette cache did not exercise hits/misses");
std::cout<<"palette exact cases=32 hits="<<gpu.texture_cache_stats().palette_hits<<" misses="<<gpu.texture_cache_stats().palette_misses<<"\n";
std::cout<<"batch cache retained="<<gpu.texture_cache_stats().batch_retained<<" adopted="<<gpu.texture_cache_stats().batch_adopted<<" misses="<<gpu.texture_cache_stats().misses<<"\n";
return 0;}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
