// Asset-free differential tests for the transformed-triangle fast path.
#include "psp_nativemaker/software_ge.hpp"
#include "psprecomp/sha256.hpp"
#include <bit>
#include <chrono>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>
using namespace psp_nativemaker;
using namespace psprecomp;
namespace {
constexpr unsigned V=0x08809000, FB=0x04000000;
void require(bool b,const char*s){if(!b)throw std::runtime_error(s);}
void set(GeRegisters&r,unsigned op,unsigned data){r.command[op]=(op<<24)|data;}
void f24(GeRegisters&r,unsigned op,float f){set(r,op,std::bit_cast<unsigned>(f)>>8);}
GeRegisters regs(bool perspective,bool depthclip,bool smooth,bool cull){
    GeRegisters r;r.vertex=V;set(r,0x12,0x19c);set(r,0x9d,64);set(r,0xd2,3);set(r,0xd5,63|(63<<10));
    r.world.values=r.view.values={1,0,0,0,1,0,0,0,1,0,0,0};r.world.written=r.view.written=0xfff;
    r.projection.values=perspective?std::array<float,16>{1,0,0,0,0,1,0,0,0,0,0,1,0,0,0,0}:std::array<float,16>{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};r.projection.written=0xffff;
    f24(r,0x42,30);f24(r,0x43,30);f24(r,0x44,100);f24(r,0x45,32);f24(r,0x46,32);f24(r,0x47,200);set(r,0x1c,depthclip);set(r,0x50,smooth);set(r,0x1d,cull);set(r,0x9b,1);return r;
}
void vert(GuestMemory&m,unsigned i,unsigned color,float x,float y,float z){auto p=V+i*16;m.store32(p,color);for(float f:{x,y,z}){p+=4;m.store32(p,std::bit_cast<unsigned>(f));}}
std::vector<std::uint8_t> read(GuestMemory&m){std::vector<std::uint8_t> out(64*64*4);m.copy_out(FB,out);return out;}
}
int main(){try{
    Runtime a,b;SoftwareGe fast,reference(false,true,true,true,true,false,false);auto&ma=a.memory();auto&mb=b.memory();std::mt19937 gen(0x073);unsigned cases=0;
    // Mix interior, exact plane, partially clipped, behind-camera and outside
    // triangles; fan/strip order, flat provoking color and smooth interpolation.
    for(unsigned trial=0;trial<360;++trial){
        bool perspective=trial&1,depth=trial&2,smooth=trial&4,cull=trial&8;unsigned prim=3+trial%3,count=prim==3?18:12;
        auto ra=regs(perspective,depth,smooth,cull),rb=ra;
        std::vector<std::uint8_t> initial(64*64*4,static_cast<std::uint8_t>(trial));ma.copy_in(FB,initial);mb.copy_in(FB,initial);
        for(unsigned i=0;i<count;++i){auto f=[&](){return float(int(gen()%65)-32)/16.f;};float x=f(),y=f(),z=f();if(trial%4==0){x*=.25f;y*=.25f;z=perspective?1.f:z*.25f;}if(trial%7==0&&i%3==0){x=1.f;y=0;z=perspective?1.f:0.f;}unsigned color=gen();vert(ma,i,color,x,y,z);vert(mb,i,color,x,y,z);}
        std::string ea,eb;try{fast.draw(ma,ra,prim,count);}catch(const std::exception&e){ea=e.what();}try{reference.draw(mb,rb,prim,count);}catch(const std::exception&e){eb=e.what();}
        require(ea==eb,"clip fault parity");require(ra.vertex==rb.vertex&&ra.index==rb.index,"stream advance parity");require(read(ma)==read(mb),"framebuffer parity");++cases;
    }
    // Small in-frustum degenerate triangles isolate transform and clipping
    // overhead without changing the reference raster arithmetic.
    constexpr unsigned count=300,draws=1000;for(unsigned i=0;i<count;++i){vert(ma,i,0xffffffff,.25f,.25f,.25f);vert(mb,i,0xffffffff,.25f,.25f,.25f);}
    auto bench=[&](SoftwareGe&ge,GuestMemory&m){auto r=regs(false,true,true,false);auto start=std::chrono::steady_clock::now();for(unsigned i=0;i<draws;++i){r.vertex=V;ge.draw(m,r,4,count);}return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();};
    std::cout<<"clip differential cases="<<cases<<" exact parity\n";
    for(unsigned i=0;i<3;++i){double f,r;if(i&1){f=bench(fast,ma);r=bench(reference,mb);}else{r=bench(reference,mb);f=bench(fast,ma);}std::cout<<"synthetic degenerate strip reference_ms="<<r<<" fast_ms="<<f<<'\n';}
    require(read(ma)==read(mb),"benchmark parity");return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
