// Differential tests for opt-in synchronous textured row workers.
#include "psp_nativemaker/software_ge.hpp"
#include <array>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <vector>
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned V=0x08809000,F=0x04000000,Z=0x04080000,W=256;
using Event=std::tuple<bool,unsigned,std::size_t>;
void workers(const char*v){
#ifdef _WIN32
    _putenv_s("NATIVEMAKER_TEXTURED_RASTER_WORKERS",v);
#else
    setenv("NATIVEMAKER_TEXTURED_RASTER_WORKERS",v,1);
#endif
}
void check(bool ok,const char*msg){if(!ok)throw std::runtime_error(msg);}
void set(GeRegisters&r,unsigned op,unsigned v){r.command[op]=(op<<24)|v;}
void vertices(GuestMemory&m,unsigned prim,unsigned flags){
    for(unsigned i=0;i<(prim==6?2:3);++i){unsigned a=V+i*16;bool x=prim==6?i==1:i==1,y=prim==6?i==1:i==2;
        m.store16(a,x?47:0);m.store16(a+2,y?45:0);m.store32(a+4,0xf1a9cce1u^(i*0x214567u));
        m.store16(a+8,(x^bool(flags&8))?W:0);m.store16(a+10,y?W:0);m.store16(a+12,1000+i*7000);}
}
GeRegisters regs(unsigned addr,unsigned tf,unsigned fmt,unsigned flags){
    GeRegisters r;r.vertex=V;set(r,0x12,0x80011e);set(r,0x9d,W);set(r,0xd2,fmt);set(r,0xd5,(W-1)|((W-1)<<10));
    set(r,0x1e,1);set(r,0xa0,addr&0xffffff);set(r,0xa8,((addr>>8)&0xf0000)|32);set(r,0xb8,0x0505);
    set(r,0xc3,tf);set(r,0xc5,0xff03);set(r,0xc6,flags&1?0x101:0);set(r,0xc7,flags&2?0x101:0);set(r,0xc9,0x100|((flags/2)%5));set(r,0x50,flags&1);
    for(unsigned i=0;i<1024;++i)r.palette[i]=static_cast<std::uint8_t>(i*37+17);r.palette_loaded=1024;
    if(flags&4){set(r,0xc2,0x10000);set(r,0xc6,0x105);set(r,0xa1,(addr+4096)&0xffffff);set(r,0xa9,(((addr+4096)>>8)&0xf0000)|16);set(r,0xb9,0x0404);}
    if(flags&1){set(r,0x9e,Z&0x1ffff0);set(r,0x9f,W);set(r,0x23,1);set(r,0xde,6);set(r,0x21,1);set(r,0xdf,0x32);set(r,0x22,1);set(r,0xdb,0xff4006);set(r,0x20,1);set(r,0xe2,0x1234);set(r,0xe3,0xfedc);set(r,0xe8,0x010203);if(fmt){set(r,0x24,1);set(r,0xdc,0xff8005);set(r,0xdd,0x030201);}}
    return r;
}
void observe(void*u,bool w,unsigned a,std::size_t n)noexcept{auto&v=*static_cast<std::vector<Event>*>(u);if(v.size()<v.capacity())v.emplace_back(w,a,n);}
}
int main(){try{
    GuestMemory a,b;SoftwareGe serial,parallel;std::mt19937 rng(11212);
    std::vector<std::uint8_t> initial(W*W*4),depth(W*W*2),tex(8192);unsigned cases=0,eligible=0,fallback=0;
    std::vector<Event> ea,eb;ea.reserve(500000);eb.reserve(500000);
    const std::array<unsigned,5> addresses={0x08810000,0x48810000,0x04100000,0x04300000,0x04200000};
    auto reset=[&](unsigned addr,unsigned prim,unsigned flags){for(auto&x:initial)x=static_cast<std::uint8_t>(rng());for(auto&x:depth)x=static_cast<std::uint8_t>(rng());for(auto&x:tex)x=static_cast<std::uint8_t>(rng());for(auto*m:{&a,&b}){m->set_vram_access_observer(nullptr,nullptr);m->clear_vram_watch_ranges();m->copy_in(F,initial);m->copy_in(Z,depth);m->copy_in(addr,tex);vertices(*m,prim,flags);}};
    for(auto addr:addresses)for(unsigned tf=0;tf<=10;++tf)for(unsigned prim:{3u,6u})for(unsigned variant=0;variant<2;++variant){
        const unsigned flags=(variant?7:0)|((tf&1)?8:0),fmt=(tf+variant)%4;reset(addr,prim,flags);
        auto r=regs(addr,tf,fmt,flags),q=r;
        workers("1");serial.draw(a,r,prim,prim==6?2:3);const auto before=parallel.row_worker_stats();workers("4");parallel.draw(b,q,prim,prim==6?2:3);const auto after=parallel.row_worker_stats();
        check(a.vram_bytes()==b.vram_bytes(),"textured row VRAM parity");check(r.vertex==q.vertex&&r.index==q.index,"vertex/index parity");
        const bool expected=addr==0x08810000||addr==0x48810000||addr==0x04200000||tf<8;
        if(expected){check(after.textured_dispatches==before.textured_dispatches+1&&after.textured_jobs==before.textured_jobs+4,"validated textured draw did not dispatch");++eligible;}else{check(after.textured_dispatches==before.textured_dispatches,"unborrowed compressed EDRAM dispatched");++fallback;}
        ++cases;
    }
    // Projective sprites retain their independent Q/S/T arithmetic.
    unsigned projective=0;
    for(unsigned trial=0;trial<8;++trial){
        reset(0x08810000,6,0);auto r=regs(0x08810000,3,3,trial&1);set(r,0x12,0x19f);set(r,0xc0,0x101);set(r,0xc7,0x101);
        r.world.values=r.view.values={1,0,0,0,1,0,0,0,1,0,0,0};r.world.written=r.view.written=0xfff;
        r.projection.values={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};r.projection.written=0xffff;
        r.texture_matrix.values={1.25f,0,1,0,1,0,0,0,0,0.25f,0.25f,1};r.texture_matrix.written=0xfff;
        for(auto [op,value]:std::array<std::pair<unsigned,float>,6>{{{0x42,128},{0x43,128},{0x44,100},{0x45,128},{0x46,128},{0x47,200}}})set(r,op,std::bit_cast<unsigned>(value)>>8);
        for(auto*m:{&a,&b})for(unsigned i=0;i<2;++i){auto addr=V+i*24;bool e=i^(trial&1),rot=trial&2;float v=e?1.0f:0.0f,x=e?1.0f:-1.0f,y=(e^rot)?1.0f:-1.0f;m->store32(addr,std::bit_cast<unsigned>(v));m->store32(addr+4,std::bit_cast<unsigned>(v));m->store32(addr+8,0xffe3b5c7u^(trial*0x2131));m->store32(addr+12,std::bit_cast<unsigned>(x));m->store32(addr+16,std::bit_cast<unsigned>(y));m->store32(addr+20,0);}
        auto q=r;workers("1");serial.draw(a,r,6,2);const auto before=parallel.row_worker_stats();workers(trial&4?"3":"2");parallel.draw(b,q,6,2);const auto after=parallel.row_worker_stats();
        check(after.textured_dispatches==before.textured_dispatches+1&&after.textured_jobs==before.textured_jobs+(trial&4?3:2),"projective sprite must dispatch");check(a.vram_bytes()==b.vram_bytes()&&r.vertex==q.vertex,"projective sprite parity");++projective;
    }
    // Observed target and source stay serial with exact event order.
    reset(0x04100000,6,1);for(auto*m:{&a,&b}){m->watch_vram_range(F,initial.size());m->watch_vram_range(Z,depth.size());m->watch_vram_range(0x04100000,tex.size());}a.set_vram_access_observer(observe,&ea);b.set_vram_access_observer(observe,&eb);
    auto r=regs(0x04100000,5,3,1),q=r;workers("1");serial.draw(a,r,6,2);const auto before=parallel.row_worker_stats();workers("4");parallel.draw(b,q,6,2);check(parallel.row_worker_stats().textured_dispatches==before.textured_dispatches,"observed draw dispatched");check(ea==eb&&!ea.empty()&&ea.size()<ea.capacity()&&a.vram_bytes()==b.vram_bytes(),"observer fallback parity");++fallback;
    // Decoded texture cache remains immutable through synchronous workers.
    serial.enable_texture_cache();parallel.enable_texture_cache();reset(0x08810000,6,1);r=regs(0x08810000,5,3,1);q=r;for(unsigned pass=0;pass<2;++pass){r.vertex=q.vertex=V;workers("1");serial.draw(a,r,6,2);workers("4");parallel.draw(b,q,6,2);check(a.vram_bytes()==b.vram_bytes(),"decoded cache worker parity");}check(parallel.texture_cache_stats().hits>0,"cache not exercised");
    // Report paired timings but do not assert speed on arbitrary hosts.
    auto bench=[&](SoftwareGe&ge,GuestMemory&m,const char*count){workers(count);auto r=regs(0x08810000,5,3,1);const auto begin=std::chrono::steady_clock::now();for(unsigned i=0;i<80;++i){r.vertex=V;ge.draw(m,r,6,2);}return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();};
    for(unsigned pair=0;pair<3;++pair){reset(0x08810000,6,1);double one,four;if(pair&1){four=bench(parallel,b,"4");one=bench(serial,a,"1");}else{one=bench(serial,a,"1");four=bench(parallel,b,"4");}check(a.vram_bytes()==b.vram_bytes(),"benchmark parity");std::cout<<"textured_sprite_pair serial_ms="<<one<<" parallel_ms="<<four<<'\n';}
    workers("1");const auto stats=parallel.row_worker_stats();
    const char* pool=std::getenv("NATIVEMAKER_RASTER_PERSISTENT_WORKERS");
    if(pool&&std::string_view(pool)=="1")check(stats.pool_threads_started==3&&stats.pooled_dispatches==stats.textured_dispatches,"persistent workers must be exercised and reused");
    else check(stats.pool_threads_started==0&&stats.pooled_dispatches==0,"persistent workers remain disabled by default");
std::cout<<"textured worker cases="<<cases<<" eligible="<<eligible<<" fallback="<<fallback<<" projective="<<projective<<" jobs="<<stats.textured_jobs<<" candidates="<<stats.textured_candidates<<" exact VRAM/observer parity\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
