#include "psp_nativemaker/software_ge.hpp"
#include <bit>
#include <iostream>
#include <stdexcept>
#include <vector>
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned V=0x08809000,FB=0x04000000,Z=0x04010000,T=0x0880a000;
void check(bool b,const char*m){if(!b)throw std::runtime_error(m);}
void set(GeRegisters&r,unsigned op,unsigned value){r.command[op]=op<<24|value;}
void f24(GeRegisters&r,unsigned op,float f){set(r,op,std::bit_cast<unsigned>(f)>>8);}
GeRegisters base(bool through=true){GeRegisters r;r.vertex=V;set(r,0x12,(through?0x800000:0)|0x19c);set(r,0x9d,16);set(r,0xd2,3);set(r,0xd5,15|(15<<10));
    r.world.values=r.view.values={1,0,0,0,1,0,0,0,1,0,0,0};r.world.written=r.view.written=0xfff;r.projection.values={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};r.projection.written=0xffff;
    f24(r,0x42,8);f24(r,0x43,8);f24(r,0x44,100);f24(r,0x45,8.5);f24(r,0x46,8.5);f24(r,0x47,200);set(r,0x1c,1);return r;}
void vert(GuestMemory&m,unsigned i,unsigned color,float x,float y,float z=0){auto p=V+i*16;m.store32(p,color);for(float f:{x,y,z}){p+=4;m.store32(p,std::bit_cast<unsigned>(f));}}
void texvert(GuestMemory&m,unsigned i,float u,float v,float x,float y){auto p=V+i*24;for(float f:{u,v}){m.store32(p,std::bit_cast<unsigned>(f));p+=4;}m.store32(p,0xffffffff);for(float f:{x,y,0.f}){p+=4;m.store32(p,std::bit_cast<unsigned>(f));}}
unsigned pixel(GuestMemory&m,unsigned x,unsigned y){return m.load32(FB+4*(16*y+x));}
}
int main(){try{Runtime rt;auto&m=rt.memory();SoftwareGe ge;auto r=base();
    vert(m,0,0xff0000ff,2.5,2.5);vert(m,1,0xff00ff00,6.5,2.5);ge.draw(m,r,1,2);
    for(unsigned x=0;x<16;++x)check(pixel(m,x,2)==(x>=2&&x<6?0xff00u:0u),"horizontal flat provoking endpoint/half-open coverage");check(r.vertex==V+32,"line stream advance");
    m.zero(FB,1024);r=base();vert(m,0,0xff0000ff,5.5,2.5);vert(m,1,0xff0000ff,5.5,6.5);vert(m,2,0xffff0000,2.5,6.5);ge.draw(m,r,2,3);
    check(pixel(m,5,2)==255&&pixel(m,5,5)==255&&pixel(m,5,6)==0xff0000&&pixel(m,3,6)==0xff0000&&pixel(m,2,6)==0,"line strip shared endpoint and reverse direction");
    m.zero(FB,1024);r=base();set(r,0x50,1);vert(m,0,0xff000000,1.5,1.5,10);vert(m,1,0xff0000ff,5.5,5.5,50);ge.draw(m,r,1,2);
    check(pixel(m,1,1)==0&&pixel(m,2,2)==64&&pixel(m,3,3)==128&&pixel(m,4,4)==191&&pixel(m,5,5)==0,"Gouraud diagonal interpolation");
    m.zero(FB,1024);r=base(false);vert(m,0,0xff0000ff,-2,0);vert(m,1,0xff00ff00,.5,0);set(r,0x1d,1);set(r,0x23,1);set(r,0x9e,Z&0x1ffff0);set(r,0x9f,16);set(r,0xde,1);ge.draw(m,r,1,2);
    check(pixel(m,0,8)==0xff00&&pixel(m,11,8)==0xff00&&pixel(m,12,8)==0&&m.load16(Z+2*(8*16))==200,"homogeneous clip, cull ignored, depth write");
    m.zero(FB,1024);r=base();vert(m,0,0xff0000ff,1.5,3.5);vert(m,1,0xff0000ff,1.5,3.5);ge.draw(m,r,1,2);check(pixel(m,1,3)==0,"zero-length segment");
    r=base();set(r,0xd4,4|(4<<10));vert(m,0,0xff0000ff,-20,5);vert(m,1,0xff0000ff,20,5);ge.draw(m,r,1,2);check(pixel(m,3,5)==0&&pixel(m,4,5)==255&&pixel(m,15,5)==255&&pixel(m,4,4)==0,"scissor and boundary tie");
    m.zero(FB,1024);r=base();vert(m,0,0xff0000ff,1,1);vert(m,1,0xff0000ff,7,1);vert(m,2,0xff0000ff,4,4);bool rejected=false;try{ge.draw(m,r,1,3);}catch(const std::runtime_error&){rejected=true;}check(rejected&&pixel(m,2,1)==0&&r.vertex==V,"incomplete line list preflight");
    r=base();set(r,0x12,0x80019f);set(r,0x1e,1);set(r,0xa0,T&0xffffff);set(r,0xa8,0x80000|4);set(r,0xb8,2);set(r,0xc3,3);set(r,0xc9,0x103);
    for(unsigned i=0;i<4;++i)m.store32(T+4*i,0xff000000|(i+1));texvert(m,0,0,0,2.5,2.5);texvert(m,1,4,0,6.5,2.5);ge.draw(m,r,1,2);
    for(unsigned i=0;i<4;++i)check(pixel(m,2+i,2)==i+1,"textured line coordinates");
    std::cout<<"GE aliased line list/strip, clipping, flat/smooth shading, scissor, depth, texture, endpoint and preflight tests passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
