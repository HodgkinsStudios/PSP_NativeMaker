#include "psp_nativemaker/software_ge.hpp"
#include <bit>
#include <iostream>
#include <stdexcept>
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned V=0x08809000,F=0x04000000;
void check(bool x,const char*m){if(!x)throw std::runtime_error(m);}
void set(GeRegisters&r,unsigned op,unsigned v){r.command[op]=(op<<24)|v;}
GeRegisters regs(unsigned fmt=3){GeRegisters r;r.vertex=V;set(r,0x12,0x80019c);set(r,0x9d,16);set(r,0xd2,fmt);set(r,0xd5,15|(15<<10));return r;}
void sprite(GuestMemory&m,unsigned c){for(unsigned i=0;i<2;++i){unsigned p=V+16*i;m.store32(p,c);m.store32(p+4,std::bit_cast<unsigned>(i?4.f:0.f));m.store32(p+8,std::bit_cast<unsigned>(i?4.f:0.f));m.store32(p+12,0);}}
}
int main(){try{Runtime rt;auto&m=rt.memory();SoftwareGe ge;
    // Independent truth-table oracle: source and destination bits enumerate
    // 00, 01, 10, 11; GE logic opcode bits are the outputs in reverse order.
    for(unsigned op=0;op<16;++op){auto r=regs();set(r,0x28,1);set(r,0xe6,op);sprite(m,0xab5ac396);m.store32(F,0x7e36a569);ge.draw(m,r,6,2);unsigned expected=0x7e000000;for(unsigned bit=0;bit<24;++bit){unsigned a=(0x5ac396>>bit)&1,b=(0x36a569>>bit)&1;expected|=((op>>(3-(a*2+b)))&1)<<bit;}check(m.load32(F)==expected,"16 GE logic truth tables / preserved stencil");}
    // Four signed nibbles per row. 8888 values clamp after the offset.
    auto r=regs();set(r,0x20,1);set(r,0xe2,0x87f0);set(r,0xe3,0x1111);set(r,0xe4,0);set(r,0xe5,0xeeee);sprite(m,0xfffe8002);m.zero(F,1024);ge.draw(m,r,6,2);
    check(m.load32(F)==0x00fe8002&&m.load32(F+4)==0x00fd7f01&&m.load32(F+8)==0x00ff8709&&m.load32(F+12)==0x00f67800,"signed dither nibble and saturation");check(m.load32(F+16*4)==0x00ff8103&&m.load32(F+16*12)==0x00fc7e00,"matrix row addressing");
    // Dither before quantization of 565/5551/4444; clear and masks retained.
    for(unsigned fmt=0;fmt<3;++fmt){r=regs(fmt);set(r,0x20,1);set(r,0xe2,0x1111);sprite(m,0xff0f0707);m.zero(F,1024);ge.draw(m,r,6,2);unsigned expected=fmt==0?(2u<<11)|(2u<<5)|1:fmt==1?(2u<<10)|(1u<<5)|1:1u<<8;check(m.load16(F)==expected,"dither before packed color quantization");}
    // Blend sum >255, negative dither: clamp only after adding offset.
    r=regs();set(r,0x20,1);set(r,0xe2,0x8888);set(r,0x21,1);set(r,0xdf,0xaa);set(r,0xe0,0xffffff);set(r,0xe1,0xffffff);sprite(m,0xff646464);m.store32(F,0x00a0a0a0);ge.draw(m,r,6,2);check(m.load32(F)==0x00fcfcfc,"dither before blend clamp");
    r=regs();set(r,0x20,1);set(r,0xe2,1);set(r,0x28,1);set(r,0xe6,6);set(r,0xe8,0xff);sprite(m,0xff101010);m.store32(F,0x34020202);ge.draw(m,r,6,2);check(m.load32(F)==0x34131302,"dither then logic then write mask");
    r=regs();set(r,0x28,1);set(r,0xe6,16);m.store32(F,0x12345678);bool bad=false;try{ge.draw(m,r,6,2);}catch(const std::runtime_error&){bad=true;}check(bad&&m.load32(F)==0x12345678&&r.vertex==V,"invalid logic rejected before writes");
    std::cout<<"GE 16 logic functions, signed 4x4 dither, packed formats, blending and mask ordering passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
