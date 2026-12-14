#include "psp_nativemaker/software_ge.hpp"
#include <array>
#include <bit>
#include <iostream>
#include <stdexcept>
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned V=0x08809000,F=0x04000000,T=0x08810000;
void check(bool x,const char*m){if(!x)throw std::runtime_error(m);}
void set(GeRegisters&r,unsigned op,unsigned v){r.command[op]=(op<<24)|v;}
GeRegisters regs(unsigned fmt,unsigned tex=T,unsigned pitch=4,unsigned width_log=2,unsigned height_log=2){GeRegisters r;r.vertex=V;set(r,0x12,0x80011f);set(r,0x9d,16);set(r,0xd2,3);set(r,0xd5,15|(15<<10));set(r,0x1e,1);set(r,0xa0,tex&0xffffff);set(r,0xa8,((tex>>8)&0xf0000)|pitch);set(r,0xb8,width_log|(height_log<<8));set(r,0xc3,fmt);set(r,0xc9,0x103);return r;}
void vertex(GuestMemory&m,unsigned i,float u,float v,unsigned x,unsigned y){auto p=V+i*20;m.store32(p,std::bit_cast<unsigned>(u));m.store32(p+4,std::bit_cast<unsigned>(v));m.store32(p+8,0xffffffff);m.store16(p+12,x);m.store16(p+14,y);m.store16(p+16,0);}
void rect(GuestMemory&m,float u0,float v0,float u1,float v1,unsigned w,unsigned h){vertex(m,0,u0,v0,0,0);vertex(m,1,u1,v1,w,h);}
void colorblock(GuestMemory&m,unsigned addr,unsigned e0,unsigned e1,unsigned selectors=0xe4e4e4e4){m.store32(addr,selectors);m.store16(addr+4,e0);m.store16(addr+6,e1);}
unsigned pixel(GuestMemory&m,unsigned x,unsigned y=0){return m.load32(F+4*(16*y+x));}
void alpha_test(GeRegisters&r,unsigned alpha){set(r,0x22,1);set(r,0xdb,2|(alpha<<8)|(255<<16));}
}
int main(){try{Runtime rt;auto&m=rt.memory();SoftwareGe ge;
    colorblock(m,T,0xf800,0x001f);rect(m,0,0,4,4,4,4);auto r=regs(8);m.zero(F,1024);ge.draw(m,r,6,2);
    check(pixel(m,0)==0xf8&&pixel(m,1)==0xf80000&&pixel(m,2)==0x5200a5&&pixel(m,3)==0xa50052,"DXT1 selector ordering and shifted RGB565 interpolation");
    colorblock(m,T,0x001f,0xf800);r=regs(8);m.zero(F,1024);m.store32(F+12,0x12345678);alpha_test(r,255);ge.draw(m,r,6,2);check(pixel(m,2)==0x7c007c&&pixel(m,3)==0x12345678,"DXT1 three-color transparent selector rejected by alpha test");
    // DXT3 uses four alpha nibbles per row, after the color block.
    colorblock(m,T,0xf800,0x001f,0);m.store32(T+8,0xf510f510);m.store32(T+12,0xf510f510);r=regs(9);alpha_test(r,80);m.zero(F,1024);ge.draw(m,r,6,2);check(pixel(m,2)==0xf8&&pixel(m,0)==0&&pixel(m,1)==0&&pixel(m,3)==0,"DXT3 explicit alpha nibble order and shift");
    // DXT5: 48 little-endian selector bits, including a selector crossing
    // the 32-bit boundary, followed by alpha endpoints. Test both branches.
    colorblock(m,T,0xf800,0x001f,0);std::uint64_t packed=0;for(unsigned i=0;i<16;++i)packed|=std::uint64_t(i%8)<<(3*i);m.store32(T+8,packed);m.store16(T+12,packed>>32);m.store8(T+14,210);m.store8(T+15,0);
    r=regs(10);alpha_test(r,180);m.zero(F,1024);ge.draw(m,r,6,2);check(pixel(m,2)==0xf8&&pixel(m,2,2)==0xf8&&pixel(m,1)==0,"DXT5 seven-step alpha interpolation");r=regs(10);alpha_test(r,150);m.zero(F,1024);ge.draw(m,r,6,2);check(pixel(m,3,2)==0xf8,"DXT5 selector crosses 32-bit boundary");
    m.store8(T+14,0);m.store8(T+15,200);r=regs(10);alpha_test(r,160);m.zero(F,1024);ge.draw(m,r,6,2);check(pixel(m,1,1)==0xf8&&pixel(m,1,3)==0xf8,"DXT5 five-step alpha interpolation");
    r=regs(10);alpha_test(r,255);m.zero(F,1024);ge.draw(m,r,6,2);check(pixel(m,3,1)==0xf8&&pixel(m,2,1)==0,"DXT5 explicit zero/full alpha");
    // Padded block pitch and partial-sized mip-level layout.
    colorblock(m,T,0xf800,0,0);colorblock(m,T+8,0x07e0,0,0);colorblock(m,T+32,0x001f,0,0);colorblock(m,T+40,0xffff,0,0);r=regs(8,T,16,3,3);rect(m,0,0,8,8,8,8);m.zero(F,1024);ge.draw(m,r,6,2);check(pixel(m,0,0)==0xf8&&pixel(m,4,0)==0xfc00&&pixel(m,0,4)==0xf80000&&pixel(m,4,4)==0xf8fcf8,"compressed padded block row pitch");
    r=regs(8,T,1,0,0);rect(m,0,0,1,1,1,1);m.zero(F,1024);ge.draw(m,r,6,2);check(pixel(m,0)==0xf8,"one-texel level still uses complete block");
    // Linear filtering operates across block boundaries, wrap/clamp remains
    // per logical texel rather than padded pitch. Exact 50/50 blend.
    r=regs(8,T,8,3,2);set(r,0xc6,0x101);rect(m,3.5f,0,4.5f,1,1,1);m.zero(F,1024);ge.draw(m,r,6,2);check(pixel(m,0)==0x7e7c,"bilinear filtering across compressed blocks");
    r=regs(8,T,8,3,2);rect(m,8,0,9,1,1,1);m.zero(F,1024);ge.draw(m,r,6,2);check(pixel(m,0)==0xf8,"compressed repeat");r=regs(8,T,8,3,2);set(r,0xc7,1);m.zero(F,1024);ge.draw(m,r,6,2);check(pixel(m,0)==0xfc00,"compressed clamp");
    // A one-block mip is selected through the existing constant LOD path.
    colorblock(m,T+0x100,0x07e0,0,0);r=regs(8);set(r,0xc2,0x10000);set(r,0xc6,4);set(r,0xc8,0x100001);set(r,0xa1,(T+0x100)&0xffffff);set(r,0xa9,0x80002);set(r,0xb9,0x101);rect(m,0,0,4,4,4,4);m.zero(F,1024);ge.draw(m,r,6,2);check(pixel(m,0)==0xfc00,"compressed constant mip selection");
    // Observe every live compressed VRAM read. No predecoded texture cache
    // may bypass a coherence observer, even across repeated draws.
    constexpr unsigned TV=0x04010000; colorblock(m,TV,0xf800,0,0);
    struct Counts{unsigned reads=0,bytes=0;};Counts observed;
    m.watch_vram_range(TV,4096);m.set_vram_access_observer([](void*opaque,bool write,std::uint32_t,std::size_t n)noexcept{if(!write){auto&c=*static_cast<Counts*>(opaque);++c.reads;c.bytes+=n;}},&observed);
    r=regs(8,TV);rect(m,0,0,1,1,1,1);m.zero(F,1024);ge.draw(m,r,6,2);check(pixel(m,0)==0xf8&&observed.reads==3&&observed.bytes==5,"DXT VRAM observed reads");
    colorblock(m,TV,0x001f,0,0);r=regs(8,TV);ge.draw(m,r,6,2);check(pixel(m,0)==0xf80000&&observed.reads==6&&observed.bytes==10,"DXT VRAM live mutation");m.set_vram_access_observer(nullptr,nullptr);m.clear_vram_watch_ranges();
    // Aliasing compressed levels use the same immutable pre-draw source as
    // non-aliasing levels. Test all compressed formats, with a subsequent draw.
    for(unsigned fmt=8;fmt<=10;++fmt){GuestMemory ref;SoftwareGe reference; m.zero(F,1024);ref.zero(F,1024);
        for(auto *mem:{&m,&ref}){colorblock(*mem,F,0xf800,0x001f);mem->store32(F+8,0x12345678);mem->store32(F+12,0xfedcba98);rect(*mem,0,0,4,4,4,4);}
        for(unsigned pass=0;pass<2;++pass){std::array<std::uint8_t,16> before{};ref.copy_out(F,before);ref.copy_in(T,before);r=regs(fmt,F);auto rr=regs(fmt,T);ge.draw(m,r,6,2);reference.draw(ref,rr,6,2);std::array<std::uint8_t,1024>a{},b{};m.copy_out(F,a);ref.copy_out(F,b);check(a==b&&r.vertex==rr.vertex,"compressed feedback snapshot parity and refresh");}}
    // Crossing VRAM mirrors or unsupported swizzling remains invalid.
    for(unsigned trial=0;trial<2;++trial){r=trial==0?regs(8,0x041ffff0,8,3,3):regs(8);if(trial==1)set(r,0xc2,1);m.store32(F,0x12345678);bool rejected=false;try{ge.draw(m,r,6,2);}catch(const std::runtime_error&){rejected=true;}check(rejected&&r.vertex==V&&pixel(m,0)==0x12345678,"compressed preflight rejection");}
    std::cout<<"PSP DXT1/3/5 selector/alpha/block pitch/partial block/filter/wrap/clamp and preflight tests passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
