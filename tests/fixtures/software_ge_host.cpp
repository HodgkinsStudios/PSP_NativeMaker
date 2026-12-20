#include "psp_nativemaker/software_ge.hpp"
#include "psp_nativemaker/display.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
#include <bit>
#include <vector>
namespace psprecomp::module_ge_fixture {void register_generated_functions(Runtime &);}
using namespace psprecomp;using namespace psp_nativemaker;
namespace {
constexpr std::uint32_t root=0x08804000,list=0x08808000,vertex=0x08809000,indices=0x0880a000,sp=0x08a20000,fb=0x04000000;
void check(bool b,const char*msg){if(!b)throw std::runtime_error(msg);}
struct F{Runtime r;std::shared_ptr<VirtualClock> c=install_system_clock(r);std::shared_ptr<SyncObjects> sy=install_sync_objects(r);std::shared_ptr<Scheduler>s=install_scheduler(r,c,sy,0x08900000,0x08910000);std::shared_ptr<Ge>g=install_ge(r,c,s);std::shared_ptr<SoftwareGe> sw=install_software_ge(g);std::shared_ptr<Display>d=install_display(r,c,s);
void vert(unsigned i,unsigned col,int x,int y,unsigned z=0){auto p=vertex+12*i;r.memory().store32(p,col);r.memory().store16(p+4,static_cast<std::uint16_t>(x));r.memory().store16(p+6,static_cast<std::uint16_t>(y));r.memory().store16(p+8,static_cast<std::uint16_t>(z));}
void texvert(unsigned i,unsigned u,unsigned v,unsigned col,int x,int y,unsigned z=0){auto p=vertex+16*i;r.memory().store16(p,u);r.memory().store16(p+2,v);r.memory().store32(p+4,col);r.memory().store16(p+8,x);r.memory().store16(p+10,y);r.memory().store16(p+12,z);}
void texvertf(unsigned i,float u,float v,unsigned col,int x,int y,unsigned z=0){auto p=vertex+20*i;r.memory().store32(p,std::bit_cast<std::uint32_t>(u));r.memory().store32(p+4,std::bit_cast<std::uint32_t>(v));r.memory().store32(p+8,col);r.memory().store16(p+12,x);r.memory().store16(p+14,y);r.memory().store16(p+16,z);}
void words(const std::vector<std::uint32_t>&w){auto p=list;for(auto x:w){r.memory().store32(p,x);p+=4;}}
void vert3f(unsigned i,unsigned color,float x,float y,float z){auto p=vertex+16*i;r.memory().store32(p,color);for(float v:{x,y,z}){p+=4;r.memory().store32(p,std::bit_cast<std::uint32_t>(v));}}
void vert3uv(unsigned i,float u,float v,float x,float y,float z){auto p=vertex+24*i;for(float a:{u,v}){r.memory().store32(p,std::bit_cast<std::uint32_t>(a));p+=4;}r.memory().store32(p,0xffffffff);for(float a:{x,y,z}){p+=4;r.memory().store32(p,std::bit_cast<std::uint32_t>(a));}}
std::uint32_t p32(unsigned x,unsigned y){return r.memory().load32(fb+(y*512+x)*4);}
void en(){AllegrexContext x{};x.set_gpr(4,list);x.set_gpr(6,0xffffffff);r.invoke_import("sceGe_user",0xAB49E76A,x);check(x.gpr[2]<0x80000000,"enqueue");}
};
unsigned f24(unsigned op,float x){return (op<<24)|(std::bit_cast<unsigned>(x)>>8);}
std::vector<unsigned> transform_words(bool perspective=false){
 std::vector<unsigned> w={0x10080000,0x01809000,0x1280019c,0x9d000200,0xd2000003,0xd5001c07};w[2]=0x1200019c;
 auto matrix=[&](unsigned op,std::initializer_list<float> values){w.push_back(op<<24);for(float x:values)w.push_back(f24(op+1,x));};
 matrix(0x3a,{1,0,0,0,1,0,0,0,1,0.5f,0,0});matrix(0x3c,{1,0,0,0,1,0,0,0,1,-0.5f,0,0});
 if(perspective)matrix(0x3e,{1,0,0,0,0,1,0,0,0,0,0,1,0,0,0,0});else matrix(0x3e,{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1});
 for(auto a:{f24(0x42,4),f24(0x43,4),f24(0x44,100),f24(0x45,12),f24(0x46,12),f24(0x47,200),0x4c000080u,0x4d000080u,0x1c000001u})w.push_back(a);return w;
}
void finish(std::vector<unsigned>&w){w.insert(w.end(),{0x04030003,0x0f000000,0x0c000000});}
}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 {F f;f.words({0xf0000000,0xf1000000,0xf2000000,0xf3000000,0xf4000000,0xf5000000,0xf6000000,0xf7000000,0xf8000000,0xf9000000,0x0f000000,0x0c000000});f.en();check(f.s->run(20,1)==Scheduler::Result::Complete,"unconfigured immediate reset point");}
 {F f;f.words({0x9d000200,0xd2000003,0xd5000c03,0xf0000010,0xf1000020,0xf6001234,0xf70000ff,0x0f000000,0x0c000000});f.en();check(f.s->run(20,1)==Scheduler::Result::Complete&&f.p32(1,2)==0x001234,"screen-space immediate point");
  f.words({0x12800000,0xf0008000,0xf1008000,0xf6000000,0xf70006ff,0xf0008040,0xf1008040,0xf60000ff,0xf70007ff,0x0f000000,0x0c000000});f.en();check(f.s->run(20,1)==Scheduler::Result::Complete&&f.p32(0,0)==255&&f.p32(3,3)==255&&f.p32(4,0)==0,"immediate sprite and through-coordinate bias");check(f.g->registers().vertex==0&&f.g->registers().index==0,"immediate path does not advance guest vertex stream");}
 {F f;auto elf=Elf32Image::from_file(argv[1]);ModuleLoader loader(f.r);loader.load("ge",elf,sha256_file(argv[1]),root);module_ge_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"immediate AOT link");
  f.r.memory().store32(fb,0x12345678);f.words({0x9d000200,0xd2000003,0xd5000c03,0xf0000000,0xf1000000,0xf7000000,0xf0000010,0xf1000020,0xf60000ff,0xf70007ff,0x0f000000,0x0c000000});
  AllegrexContext x{};x.pc=root;x.set_gpr(4,list);x.set_gpr(29,sp);x.set_gpr(31,0xfffffff0);f.s->adopt(x,32);
  check(f.s->run(50,8)==Scheduler::Result::Complete&&f.p32(0,0)==0x12000000&&f.p32(1,2)==255,"generated immediate points, configured zero point really renders");}
 {F f;f.words({0x9d000200,0xd2000003,0xd5000c03,0xf0000000,0xf1000000,0xf60000ff,0xf70004ff,0xf0000040,0xf70007ff,0xf0000000,0xf1000040,0xf70007ff,0xf0000040,0xf70007ff,0x0f000000,0x0c000000});f.en();check(f.s->run(20,1)==Scheduler::Result::Complete&&f.p32(0,0)==255&&f.p32(3,3)==255,"immediate triangle strip");}
 {F f;f.words({0x9d000200,0xd2000003,0xd5000c03,0xf70003ff,0xe80000ff,0x0f000000,0x0c000000});f.en();check(f.s->run(20,1)==Scheduler::Result::Fault&&f.p32(0,0)==0,"incomplete immediate state change rejected");}
 {F f;f.words({0x9d000200,0xd2000003,0xd5000c03,0xf7000700,0x0f000000,0x0c000000});f.en();check(f.s->run(20,1)==Scheduler::Result::Fault,"keep-previous without a primitive rejected");}
 {F f;auto w=transform_words();w[2]=0x1204019c;w.push_back(f24(0x2c,0.5f));w.push_back(f24(0x2d,0.5f));
  f.vert3f(0,0xff0000ff,-1,0,0);f.vert3f(1,0xff00ff00,1,0,0);
  w.insert(w.end(),{0x04000001,0x0f000000,0x0c000000});f.words(w);f.en();
  check(f.s->run(20,1)==Scheduler::Result::Complete,"transformed morph point");check(f.p32(4,4)==0x008080&&f.g->registers().vertex==vertex+32,"weighted morph position/color and full stride");
  w[2]=0x1284019c;f.words(w);f.en();check(f.s->run(20,1)==Scheduler::Result::Fault,"through morph rejected explicitly");}
 {F f;auto elf=Elf32Image::from_file(argv[1]);ModuleLoader loader(f.r);loader.load("ge",elf,sha256_file(argv[1]),root);module_ge_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"link synthetic PRX");
  f.vert(0,0xff000000,2,3);f.vert(1,0x7f332211,7,8);
  f.r.memory().store32(fb+4*(3*512+2),0xaa000000);
  f.words({0x10080000,0x01809000,0x1280011c,0x9c000000,0x9d000200,0xd2000003,0xd4000000,0xd5043ddf,0x04060002,0x0f000000,0x0c000000});
  AllegrexContext x{};x.pc=root;x.set_gpr(4,list);x.set_gpr(29,sp);x.set_gpr(31,0xfffffff0);auto id=f.s->adopt(x,32);
  check(f.s->run(50,8)==Scheduler::Result::Complete&&f.s->context(id)->gpr[2]==0,"generated raster list sync");
  check(f.p32(2,3)==0xaa332211&&f.p32(6,7)==0x00332211&&f.p32(7,7)==0&&f.p32(2,2)==0,"sprite coverage and preserved stencil");
  auto image=f.d->capture_rgba();auto p=(3*480+2)*4;check(image[p]==0x11&&image[p+1]==0x22&&image[p+2]==0x33&&image[p+3]==255,"guest EDRAM to LCD scanout");
  check(f.g->registers().vertex==vertex+24,"vertex advance");
 }
 {F f;f.vert(0,0xff0000ff,0,0);f.vert(1,0xff00ff00,8,0);f.vert(2,0xffff0000,0,8);
  f.r.memory().store8(indices,0);f.r.memory().store8(indices+1,1);f.r.memory().store8(indices+2,2);
  f.words({0x10080000,0x01809000,0x0280a000,0x1280091c,0x50000001,0x9c000000,0x9d000200,0xd2000003,0xd4000802,0xd5001405,0x04030003,0x0f000000,0x0c000000});
  f.en();check(f.s->run(10,1)==Scheduler::Result::Complete,"indexed gouraud triangle");check(f.p32(2,2)==0x00505060,"barycentric interpolation");check(f.p32(1,2)==0&&f.p32(2,1)==0&&f.p32(5,5)==0,"scissor clipping and outside triangle");check(f.g->registers().index==indices+3&&f.g->registers().vertex==vertex,"index advance");
 }
 // Equal smooth colors must render identically to flat color without changing coverage.
 {F smooth,flat;for(auto* f:{&smooth,&flat}){f->vert(0,0xff907253,0,0);f->vert(1,0xff907253,8,0);f->vert(2,0xff907253,0,8);f->vert(3,0xff907253,8,8);f->words({0x10080000,0x01809000,0x1280011c,0x50000000u|(f==&smooth?1u:0u),0x9d000200,0xd2000003,0xd5001c07,0x04040004,0x0f000000,0x0c000000});f->en();check(f->s->run(10,1)==Scheduler::Result::Complete,"uniform smooth strip");}
  check(smooth.p32(2,2)==0x00907253&&smooth.d->capture_rgba()==flat.d->capture_rgba(),"uniform smooth and flat pixels match");}
 for(unsigned fmt=0;fmt<4;++fmt){F f;f.vert(0,0,0,0);f.vert(1,0xff0000ff,1,1);f.words({0x10080000,0x01809000,0x1280011c,0x9d000200,0xd2000000|fmt,0xd3000301,0xd5000401,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete,"color/stencil clear");auto value=fmt==3?f.p32(0,0):f.r.memory().load16(fb);std::uint32_t expected[]={0x1f,0x801f,0xf00f,0xff0000ff};check(value==expected[fmt],"framebuffer packing");}
 {F f;f.vert(0,0,0,0);f.vert(1,0xff0000ff,2,2);f.words({0x10080000,0x01809000,0x1280011c,0x9d000200,0xd2000003,0xd5000401,0x1e000001,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Fault&&f.p32(0,0)==0,"reject unsupported texturing before writes");}
 {F f;constexpr auto zbuf=fb+0x100000;f.vert(0,0,0,0,600);f.vert(1,0xff0000ff,4,4,600);f.vert(2,0,0,0,900);f.vert(3,0xff00ff00,4,4,900);f.vert(4,0,0,0,300);f.vert(5,0xffff0000,2,2,300);
  f.words({0x10080000,0x01809000,0x1280011c,0x9d000200,0x9e100000,0x9f000200,0xd2000003,0xd5000c03,0xd3000701,0x04060002,0xd3000000,0x23000001,0xde000004,0x04060002,0x04060002,0x0f000000,0x0c000000});
  f.en();if(f.s->run(20,1)!=Scheduler::Result::Complete)throw std::runtime_error("depth clear and less test: "+f.r.stop_reason());check(f.p32(1,1)==0xffff0000&&f.r.memory().load16(zbuf+2*(512+1))==300,"near sprite wins and depth updated");check(f.p32(3,3)==0xff0000ff&&f.r.memory().load16(zbuf+2*(3*512+3))==600,"far sprite rejected by depth test");
  f.vert(0,0,0,0,100);f.vert(1,0xff00ff00,4,4,100);f.words({0x01809000,0xe7000001,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(1,1)==0xff00ff00&&f.r.memory().load16(zbuf+2*(512+1))==300,"depth write disable preserves depth");
  f.vert(0,0,0,0,500);f.vert(1,0xff00ffff,4,4,500);f.words({0x01809000,0xde000006,0xe7000000,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(1,1)==0xff00ffff&&f.r.memory().load16(zbuf+2*(512+1))==500,"greater compare");
 }
 // Hot pixel accessors must preserve watched EDRAM reads and writes.
 for(unsigned fmt:{0u,3u}){F f;f.vert(0,0,0,0);f.vert(1,0xff0000ff,1,1);f.words({0x10080000,0x01809000,0x1280011c,0x9d000200,0xd2000000|fmt,0xd5000401,0x04060002,0x0f000000,0x0c000000});
  struct Counts{unsigned reads=0,writes=0;std::size_t width=0;} counts;auto cb=[](void *u,bool write,std::uint32_t,std::size_t width)noexcept{auto &c=*static_cast<Counts*>(u);if(write)++c.writes;else ++c.reads;c.width=width;};
  f.r.memory().set_vram_access_observer(cb,&counts);f.r.memory().watch_vram_range(fb,4);f.en();check(f.s->run(10,1)==Scheduler::Result::Complete,"watched framebuffer draw");
  check(counts.reads==1&&counts.writes==1&&counts.width==(fmt==3?4:2),"pixel fast path retains observer width and read/write notifications");f.r.memory().set_vram_access_observer(nullptr,nullptr);}
 // Actual generated AOT submission of textured sprite; alpha test precedes depth writes.
 {F f;auto elf=Elf32Image::from_file(argv[1]);ModuleLoader loader(f.r);loader.load("ge",elf,sha256_file(argv[1]),root);module_ge_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"textured synthetic PRX link");
  constexpr unsigned tex=0x0880b000,zbuf=fb+0x100000;f.texvert(0,0,0,0xffffffff,0,0,100);f.texvert(1,2,2,0xffffffff,4,4,100);
  f.r.memory().store32(tex,0xff0000ff);f.r.memory().store32(tex+4,0x0000ff00);f.r.memory().store32(tex+32,0xffff0000);f.r.memory().store32(tex+36,0xffffffff);for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x)f.r.memory().store16(zbuf+2*(y*512+x),500);
  f.words({0x10080000,0x01809000,0x1280011e,0x9d000200,0x9e100000,0x9f000200,0xd2000003,0xd5000c03,0x1e000001,0xa080b000,0xa8080008,0xb8000101,0xc3000003,0xc9000103,0x22000001,0xdbff0006,0x23000001,0xde000004,0x04060002,0x0f000000,0x0c000000});
  AllegrexContext x{};x.pc=root;x.set_gpr(4,list);x.set_gpr(29,sp);x.set_gpr(31,0xfffffff0);auto id=f.s->adopt(x,32);
  if(f.s->run(50,8)!=Scheduler::Result::Complete)throw std::runtime_error("generated texture draw: "+f.r.stop_reason());check(f.s->context(id)->gpr[2]==0,"texture draw return");
  check(f.p32(0,0)==0xff&&f.p32(1,1)==0xff&&f.p32(2,0)==0&&f.p32(0,2)==0xff0000&&f.p32(3,3)==0xffffff,"nearest texture and alpha rejection");check(f.r.memory().load16(zbuf)==100&&f.r.memory().load16(zbuf+2*2)==500,"alpha rejection prevents depth write");check(f.g->registers().vertex==vertex+32,"UV vertex stride");
  auto image=f.d->capture_rgba();check(image[0]==255&&image[1]==0&&image[2]==0&&image[8]==0&&image[9]==0,"textured EDRAM scanout");
 }
 for(unsigned fmt=0;fmt<4;++fmt){F f;constexpr auto tex=0x0880b000u;f.texvert(0,0,0,0xffffffff,0,0);f.texvert(1,1,1,0xff808080,1,1);const unsigned colors[]={0x001f,0x801f,0xf00f,0xff0000ff};if(fmt==3)f.r.memory().store32(tex,colors[fmt]);else f.r.memory().store16(tex,colors[fmt]);
  f.words({0x10080000,0x01809000,0x1280011e,0x9d000200,0xd2000003,0xd5000000,0x1e000001,0xa080b000,0xa8080008,0xb8000000,0xc3000000|fmt,0xc9000100,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0x80,"direct texture format and modulation");
 }
 {F f;constexpr auto tex=0x0880b000u;f.r.memory().store32(tex,0xff0000ff);f.r.memory().store32(tex+4,0xff000000);f.texvert(0,0,0,0xffffffff,0,0);f.texvert(1,4,1,0xffffffff,4,1);
  f.words({0x10080000,0x01809000,0x1280011e,0x9d000200,0xd2000003,0xd5000003,0x1e000001,0xa080b000,0xa8080008,0xb8000001,0xc3000003,0xc9000103,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==255&&f.p32(1,0)==0&&f.p32(2,0)==255,"repeat sampling");
  f.words({0x01809000,0xc7000101,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(2,0)==0,"clamp sampling");
  f.texvert(0,0,0,0xffffffff,0,0);f.texvert(1,2,1,0xffffffff,1,1);f.words({0x01809000,0xc6000101,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==128,"bilinear texel-center average");
  f.words({0x01809000,0xc6000107,0xc8000002,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==128,"single-level trilinear collapses to linear");
 }
 {F f;constexpr auto tex=0x0880b000u;f.r.memory().store32(tex,0xff0000ff);f.r.memory().store32(tex+4,0xff00ff00);f.r.memory().store32(tex+32,0xffff0000);f.r.memory().store32(tex+36,0xffffffff);
  f.texvertf(0,-0.5f,-0.5f,0xffffffff,0,0);f.texvertf(1,3.5f,-0.5f,0xffffffff,4,0);f.texvertf(2,-0.5f,3.5f,0xffffffff,0,4);
  f.words({0x10080000,0x01809000,0x1280011f,0x9d000200,0xd2000003,0xd5000c03,0x1e000001,0xa080b000,0xa8080008,0xb8000101,0xc3000003,0xc9000103,0x04030003,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff&&f.p32(1,0)==0xff00&&f.p32(0,1)==0xff0000&&f.p32(1,1)==0xffffff,"float UV triangle interpolation");check(f.g->registers().vertex==vertex+60,"float UV stride");
 }
 {F f;constexpr auto tex=0x0880b000u;f.r.memory().store32(tex,0x80808080);f.texvert(0,0,0,0xffffffff,0,0);f.texvert(1,1,1,0xff202020,1,1);
  f.words({0x10080000,0x01809000,0x1280011e,0x9d000200,0xd2000003,0xd5000000,0x1e000001,0xa080b000,0xa8080008,0xb8000000,0xc3000003,0xc9000101,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0x505050,"decal alpha interpolation");
  f.words({0x01809000,0xc9000102,0xca000000,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0x101010,"texture environment blend");
  f.words({0x01809000,0xc9010104,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xffffff,"add and double saturate");
 }
 {F f;f.r.memory().store32(fb,0xff123456);f.texvert(0,0,0,0xffffffff,0,0);f.texvert(1,1,1,0xffffffff,2,2);f.words({0x10080000,0x01809000,0x1280011e,0x9d000200,0xd2000003,0xd5000401,0x1e000001,0xa0000000,0xa8040008,0xb8000000,0xc3000003,0xc9000103,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff123456&&f.p32(1,1)==0x00123456&&f.p32(2,2)==0,"texture feedback snapshot and coverage");}
 // Distinct mip memory, LOD modes, signed bias and trilinear sampling.
 {F f;constexpr unsigned l0=0x0880b000,l1=0x0880c000;
  for(unsigned i=0;i<16;++i)f.r.memory().store32(l0+4*i,0xff0000ff);
  for(unsigned i=0;i<4;++i)f.r.memory().store32(l1+4*i,0xff00ff00);
  f.texvert(0,0,0,0xffffffff,0,0);f.texvert(1,4,4,0xffffffff,2,2);
  f.words({0x10080000,0x01809000,0x1280011e,0x9d000200,0xd2000003,0xd5000404,0x1e000001,0xa080b000,0xa8080004,0xb8000202,0xa180c000,0xa9080002,0xb9000101,0xc3000003,0xc2010000,0xc6000004,0xc9000103,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(20,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff00,"auto minification selects level one");
  f.words({0x01809000,0xc6000006,0xc8080001,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(20,1)==Scheduler::Result::Complete&&f.p32(0,0)==0x008080,"constant half LOD blends red and green");
  f.words({0x01809000,0xc8000002,f24(0xd0,1),0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(20,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff00,"slope selects level one");
  f.words({0x01809000,0xc8f00000,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(20,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff,"negative LOD bias");
  f.words({0x01809000,0xc6000000,0xa1000000,0xa9000002,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(20,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff,"disabled mip levels are not validated or sampled");
  f.r.memory().store32(fb,0x12345678);f.words({0x01809000,0xc6000004,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(20,1)==Scheduler::Result::Fault&&f.p32(0,0)==0x12345678,"invalid lower mip rejects before writes");
 }
 {F f;constexpr unsigned l0=0x0880b000,l1=0x0880c000,pal=0x0880d000;
  f.r.memory().store8(l0,0x11);f.r.memory().store8(l1,1);f.r.memory().store32(pal+4,0xff0000ff);f.r.memory().store32(pal+17*4,0xffff0000);
  f.texvert(0,0,0,0xffffffff,0,0);f.texvert(1,1,1,0xffffffff,1,1);
  f.words({0x10080000,0x01809000,0x1280011e,0x9d000200,0xd2000003,0xd5000000,0x1e000001,0xa080b000,0xa8080002,0xb8000001,0xa180c000,0xa9080001,0xb9000000,0xb080d000,0xb1080000,0xc4000003,0xc500ff03,0xc3000004,0xc2010100,0xc6000004,0xc8100001,0xc9000103,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(20,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff0000,"non-shared CLUT4 uses level bank");
  f.words({0x01809000,0xc2010000,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(20,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff,"shared CLUT4 uses same bank");
 }
 // Five swizzled indexed levels with distinct pitch, source base and colors.
 {F f;constexpr unsigned pal=0x0880d000;std::vector<unsigned> w={0x10080000,0x01809000,0x1280011e,0x9d000200,0xd2000003,0xd5000000,0x1e000001,0xb080d000,0xb1080000,0xc4000001,0xc500ff03,0xc3000005,0xc2040001,0xc6000107,0xc9000103};
  for(unsigned i=0;i<5;++i){unsigned dim=16u>>i,addr=0x0880b000+i*0x200;f.r.memory().store32(pal+4*i,0xff000000|(i*40));for(unsigned y=0;y<dim;++y)for(unsigned x=0;x<dim;++x)f.r.memory().store8(addr+y/8*128+(y%8)*16+x,i);w.insert(w.end(),{((0xa0+i)<<24)|(addr&0xffffff),((0xa8+i)<<24)|0x80010,((0xb8+i)<<24)|(4-i)*0x101});}
  f.texvert(0,0,0,0xffffffff,0,0);f.texvert(1,16,16,0xffffffff,1,1);w.insert(w.end(),{0xc8000000,0x04060002,0x0f000000,0x0c000000});f.words(w);f.en();check(f.s->run(30,1)==Scheduler::Result::Complete&&f.p32(0,0)==160,"five swizzled CLUT8 mip levels auto select last");
  f.words({0x01809000,0xc8380001,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(30,1)==Scheduler::Result::Complete&&f.p32(0,0)==140,"swizzled CLUT8 trilinear across levels three and four");
 }
 // Different minification/magnification kernels with no mip chain.
 {F f;constexpr unsigned tex=0x0880b000;f.r.memory().store32(tex,0xff0000ff);f.r.memory().store32(tex+4,0xff000000);
  f.texvertf(0,0.5f,0,0xffffffff,0,0);f.texvertf(1,1.5f,1,0xffffffff,2,1);
  f.words({0x10080000,0x01809000,0x1280011f,0x9d000200,0xd2000003,0xd5000001,0x1e000001,0xa080b000,0xa8080002,0xb8000001,0xc3000003,0xc6000100,0xc9000103,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(20,1)==Scheduler::Result::Complete&&f.p32(0,0)==191,"magnification uses linear filter");
  f.texvertf(0,0,0,0xffffffff,0,0);f.texvertf(1,2,1,0xffffffff,1,1);f.words({0x01809000,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(20,1)==Scheduler::Result::Complete&&f.p32(0,0)==0,"minification uses nearest filter");
 }
 // CLUT index transform: shift two, mask three, OR bank 16. Test every index width.
 for(unsigned fmt=4;fmt<8;++fmt){F f;constexpr auto tex=0x0880b000u,pal=0x0880c000u;
  f.r.memory().store32(pal+17*4,0xff0000ff);f.r.memory().store32(pal+18*4,0xff00ff00);
  if(fmt==4)f.r.memory().store8(tex,0x84);else if(fmt==5){f.r.memory().store8(tex,4);f.r.memory().store8(tex+1,8);}else if(fmt==6){f.r.memory().store16(tex,4);f.r.memory().store16(tex+2,8);}else {f.r.memory().store32(tex,4);f.r.memory().store32(tex+4,8);}
  f.texvert(0,0,0,0xffffffff,0,0);f.texvert(1,2,1,0xffffffff,2,1);
  f.words({0x10080000,0x01809000,0x1280011e,0x9d000200,0xd2000003,0xd5000001,0x1e000001,0xa080b000,0xa8080008,0xb8000001,0xc3000000|fmt,0xb080c000,0xb1080000,0xc4000003,0xc501030b,0xc9000103,0x04060002,0x0f000000,0x0c000000});
  if(fmt==4){auto elf=Elf32Image::from_file(argv[1]);ModuleLoader loader(f.r);loader.load("ge",elf,sha256_file(argv[1]),root);module_ge_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"CLUT PRX link");AllegrexContext x{};x.pc=root;x.set_gpr(4,list);x.set_gpr(29,sp);x.set_gpr(31,0xfffffff0);f.s->adopt(x,32);}else f.en();
  if(f.s->run(50,8)!=Scheduler::Result::Complete)throw std::runtime_error("CLUT draw: "+f.r.stop_reason());check(f.p32(0,0)==0xff&&f.p32(1,0)==0xff00,"CLUT index format and bank transform");
  f.r.memory().store32(pal+17*4,0xffff0000);f.words({0x01809000,0xc4000001,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff,"partial CLUT load retains previous tail");
  f.words({0x01809000,0xc4000003,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff0000,"palette reload changes color");
  if(fmt==4)f.r.memory().store8(tex,0x88);else if(fmt==5)f.r.memory().store8(tex,8);else if(fmt==6)f.r.memory().store16(tex,8);else f.r.memory().store32(tex,8);
  f.words({0x01809000,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff00,"indexed texel edits visible on next draw without palette reload");
 }
 for(unsigned pf=0;pf<3;++pf){F f;constexpr auto tex=0x0880b000u,pal=0x0880c000u;const unsigned colors[]={0x001f,0x801f,0xf00f};f.r.memory().store16(pal+257*2,colors[pf]);f.r.memory().store8(tex,1);f.texvert(0,0,0,0xffffffff,0,0);f.texvert(1,1,1,0xffffffff,1,1);
  f.words({0x10080000,0x01809000,0x1280011e,0x9d000200,0xd2000003,0xd5000000,0x1e000001,0xa080b000,0xa8080008,0xb8000000,0xc3000005,0xb080c000,0xb1080000,0xc40000a0,0xc510ff00|pf,0xc9000103,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==255,"16-bit palette format and high bank");}
 {F f;constexpr auto tex=0x0880b000u;f.r.memory().store32(tex,0xff0000ff);f.r.memory().store32(tex+128,0xff00ff00);f.r.memory().store32(tex+256,0xffff0000);f.r.memory().store32(tex+384,0xffffffff);
  for(unsigned i=0;i<4;++i){auto u=(i&1)*4,v=(i>>1)*8;f.texvert(i*2,u,v,0xffffffff,i,0);f.texvert(i*2+1,u+1,v+1,0xffffffff,i+1,1);}
  f.words({0x10080000,0x01809000,0x1280011e,0x9d000200,0xd2000003,0xd5000003,0x1e000001,0xa080b000,0xa8080008,0xb8000403,0xc3000003,0xc2000001,0xc9000103,0x04060008,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff&&f.p32(1,0)==0xff00&&f.p32(2,0)==0xff0000&&f.p32(3,0)==0xffffff,"swizzled direct texture across both tile dimensions");}
 {F f;constexpr auto tex=0x0880b000u,pal=0x0880c000u;f.r.memory().store32(pal+4,0xff0000ff);f.r.memory().store32(pal+8,0xff00ff00);f.r.memory().store8(tex+128,0x21);f.texvert(0,0,8,0xffffffff,0,0);f.texvert(1,2,9,0xffffffff,2,1);
  f.words({0x10080000,0x01809000,0x1280011e,0x9d000200,0xd2000003,0xd5000001,0x1e000001,0xa080b000,0xa8080020,0xb8000405,0xc3000004,0xc2000001,0xb080c000,0xb1080000,0xc4000001,0xc500ff03,0xc9000103,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff&&f.p32(1,0)==0xff00,"swizzled CLUT4 nibble order");}
 {F f;constexpr auto tex=0x0880b000u,pal=0x0880c000u;f.r.memory().store8(tex,1);f.r.memory().store8(tex+1,15);f.r.memory().store32(pal+4,0xff0000ff);f.texvert(0,0,0,0xffffffff,0,0);f.texvert(1,2,1,0xffffffff,2,1);
  f.words({0x10080000,0x01809000,0x1280011e,0x9d000200,0xd2000003,0xd5000001,0x1e000001,0xa080b000,0xa8080008,0xb8000001,0xc3000005,0xb080c000,0xb1080000,0xc4000001,0xc500ff03,0xc9000103,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Fault&&f.p32(0,0)==0&&f.p32(1,0)==0,"unloaded palette rejects before fragment writes");}
 // Full-domain RAM palette proof must not weaken the conservative scan
 // when a partially loaded palette could contain an unreferenced invalid texel.
 {F f;constexpr auto tex=0x0880b000u,pal=0x0880c000u;f.r.memory().store8(tex,1);f.r.memory().store8(tex+1,255);f.r.memory().store32(pal+4,0xff0000ff);f.texvert(0,0,0,0xffffffff,0,0);f.texvert(1,1,1,0xffffffff,1,1);
  f.words({0x10080000,0x01809000,0x1280011e,0x9d000200,0xd2000003,0xd5000000,0x1e000001,0xa080b000,0xa8080008,0xb8000001,0xc3000005,0xb080c000,0xb1080000,0xc4000001,0xc500ff03,0xc9000103,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Fault&&f.p32(0,0)==0,"partial palette rejects unsampled invalid texel before writes");}
 // VRAM reads remain observable even if the entire index domain is loaded.
 {F f;constexpr auto tex=0x04100000u,pal=0x0880c000u;f.r.memory().store8(tex,1);f.r.memory().store8(tex+1,2);f.r.memory().store32(pal+4,0xff0000ff);f.r.memory().store32(pal+8,0xff00ff00);f.texvert(0,0,0,0xffffffff,0,0);f.texvert(1,1,1,0xffffffff,1,1);
  f.words({0x10080000,0x01809000,0x1280011e,0x9d000200,0xd2000003,0xd5000000,0x1e000001,0xa0100000,0xa8040002,0xb8000001,0xc3000005,0xb080c000,0xb1080000,0xc4000020,0xc500ff03,0xc9000103,0x04060002,0x0f000000,0x0c000000});
  unsigned reads=0;auto cb=[](void *u,bool write,std::uint32_t address,std::size_t width)noexcept{if(!write&&address>=0x100000&&address<0x100002&&width==1)++*static_cast<unsigned*>(u);};f.r.memory().set_vram_access_observer(cb,&reads);f.r.memory().watch_vram_range(tex,2);f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff&&reads==3,"full VRAM palette retains two preflight reads and one sample");f.r.memory().set_vram_access_observer(nullptr,nullptr);}
 // Palette interpretation changes between draws even without a new CLUT load.
 {F f;constexpr auto tex=0x0880b000u,pal=0x0880c000u;
  f.r.memory().store8(tex,1);f.r.memory().store32(pal,0x07e0001f);f.r.memory().store32(pal+4,0xffff0000);
  f.texvert(0,0,0,0xffffffff,0,0);f.texvert(1,1,1,0xffffffff,1,1);
  f.words({0x10080000,0x01809000,0x1280011e,0x9d000200,0xd2000003,0xd5000000,0x1e000001,0xa080b000,0xa8080008,0xb8000000,0xc3000005,0xb080c000,0xb1080000,0xc4000001,0xc500ff03,0xc9000103,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff0000,"palette snapshot RGBA8888");
  f.words({0x01809000,0xc500ff00,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff00,"palette snapshot reinterprets 565 without CLUT load");
  f.words({0x01809000,0xc5000000,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff,"palette mask changes without reload");}
 // Real generated AOT submission of alpha blended sprite; preserve stencil.
 {F f;auto elf=Elf32Image::from_file(argv[1]);ModuleLoader loader(f.r);loader.load("ge",elf,sha256_file(argv[1]),root);module_ge_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"blend PRX link");f.vert(0,0,0,0);f.vert(1,0x800000ff,1,1);f.r.memory().store32(fb,0x7fff0000);
  f.words({0x10080000,0x01809000,0x1280011c,0x9d000200,0xd2000003,0xd5000000,0x21000001,0xdf000032,0x04060002,0x0f000000,0x0c000000});AllegrexContext x{};x.pc=root;x.set_gpr(4,list);x.set_gpr(29,sp);x.set_gpr(31,0xfffffff0);auto id=f.s->adopt(x,32);check(f.s->run(50,8)==Scheduler::Result::Complete&&f.s->context(id)->gpr[2]==0&&f.p32(0,0)==0x7f7f0080,"AOT alpha blend and stencil preservation");}
 for(unsigned eq=0;eq<6;++eq){F f;f.vert(0,0,0,0);f.vert(1,0xff102080,1,1);f.r.memory().store32(fb,0x33504030);const unsigned expected[]={0x336060b0,0x33000050,0x33402000,0x33102030,0x33504080,0x33402050};
  f.words({0x10080000,0x01809000,0x1280011c,0x9d000200,0xd2000003,0xd5000000,0x21000001,0xdf0000aa|(eq<<8),0xe0ffffff,0xe1ffffff,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==expected[eq],"blend equation and fixed factors");}
 {F f;constexpr auto zbuf=fb+0x100000;f.r.memory().store32(fb,0x100000ff);f.r.memory().store16(zbuf,500);f.vert(0,0,0,0,600);f.vert(1,0xff00ff00,1,1,600);
  f.words({0x10080000,0x01809000,0x1280011c,0x9d000200,0x9e100000,0x9f000200,0xd2000003,0xd5000000,0x24000001,0xdcff1202,0xdd030402,0x23000001,0xde000004,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0x120000ff&&f.r.memory().load16(zbuf)==500,"stencil fail replacement preserves RGB/depth");
  f.words({0x01809000,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0x130000ff&&f.r.memory().load16(zbuf)==500,"depth fail increments stencil only");
  f.vert(0,0,0,0,100);f.vert(1,0xff00ff00,1,1,100);f.words({0x01809000,0xdcff1302,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xec00ff00&&f.r.memory().load16(zbuf)==100,"depth pass inverts stencil and writes color/depth");
  f.vert(0,0,0,0,50);f.vert(1,0xff0000ff,1,1,50);f.words({0x01809000,0x27000001,0xd8000002,0xd900ff00,0xda00ff00,0xdcff0001,0xdd010101,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xec00ff00&&f.r.memory().load16(zbuf)==100,"color reject precedes stencil/depth");
  f.words({0x01809000,0x27000000,0xe90000f0,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xe00000ff&&f.r.memory().load16(zbuf)==50,"stencil write mask and depth pass");
 }
 for(unsigned fmt=1;fmt<=2;++fmt){F f;f.r.memory().store16(fb,fmt==1?0x8000:0xe000);f.vert(0,0,0,0);f.vert(1,0xff0000ff,1,1);f.words({0x10080000,0x01809000,0x1280011c,0x9d000200,0xd2000000|fmt,0xd5000000,0x24000001,0xdcff0001,fmt==1?0xdd030000u:0xdd040000u,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.r.memory().load16(fb)==(fmt==1?0x001f:0xf00f),"packed stencil invert/increment");}
 // Large counts of tiny primitives no longer inherit the full scissor cost.
 {F f;for(unsigned i=0;i<900;++i){f.vert(3*i,0xff0000ff,0,0);f.vert(3*i+1,0xff0000ff,2,0);f.vert(3*i+2,0xff0000ff,0,2);}f.words({0x10080000,0x01809000,0x1280011c,0x9d000200,0xd2000003,0xd5043ddf,0x04030000|2700,0x0f000000,0x0c000000});f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(0,0)==255,"actual small triangle boxes fit raster budget");}
 {F f;for(unsigned i=0;i<900;++i){f.vert(2*i,0xff0000ff,0,0);f.vert(2*i+1,0xff0000ff,480,272);}f.words({0x10080000,0x01809000,0x1280011c,0x9d000200,0xd2000003,0xd5043ddf,0x04060000|1800,0x0f000000,0x0c000000});f.en();check(f.s->run(100,1)==Scheduler::Result::Fault&&f.p32(0,0)==0&&f.r.stop_reason().find("workload limit")!=std::string::npos,"large repeated sprites still rejected before writes");}
 // Transformed triangle submitted through real generated native AOT.
 {F f;auto elf=Elf32Image::from_file(argv[1]);ModuleLoader loader(f.r);loader.load("ge",elf,sha256_file(argv[1]),root);module_ge_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"transform PRX link");
 f.vert3f(0,0xff0000ff,-1,-1,0);f.vert3f(1,0xff0000ff,1,-1,0);f.vert3f(2,0xff0000ff,-1,1,0);auto w=transform_words();w.insert(w.end(),{0x9e100000,0x9f000200,0x23000001,0xde000001});finish(w);f.words(w);AllegrexContext x{};x.pc=root;x.set_gpr(4,list);x.set_gpr(29,sp);x.set_gpr(31,0xfffffff0);f.s->adopt(x,32);
 if(f.s->run(100,8)!=Scheduler::Result::Complete)throw std::runtime_error("native transform draw: "+f.r.stop_reason());check(f.p32(1,1)==255&&f.p32(7,7)==0&&f.r.memory().load16(fb+0x100000+2*(512+1))==200,"world/view/projection, viewport offsets and depth");}
 {F f;f.vert3f(0,0xff00ff00,-2,-1,0);f.vert3f(1,0xff00ff00,0,-1,0);f.vert3f(2,0xff00ff00,0,1,0);auto w=transform_words();finish(w);f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(1,2)==0xff00&&f.p32(4,2)==0,"homogeneous left clip");}
 {F f;f.vert3f(0,0xff00ff00,-1,-1,2);f.vert3f(1,0xff00ff00,1,-1,2);f.vert3f(2,0xff00ff00,-1,1,2);auto w=transform_words();finish(w);f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(1,1)==0,"far-plane clip");}
 {F f;auto w=transform_words(true);w[2]=0x1200019f;w.insert(w.end(),{0x1e000001,0xa080b000,0xa8080008,0xb8000002,0xc3000003,0xc9000103,f24(0x48,1),f24(0x49,1)});finish(w);f.vert3uv(0,0,0,-1,-1,1);f.vert3uv(1,1,0,2,-2,2);f.vert3uv(2,0,0,-1,1,1);for(unsigned i=0;i<4;++i)f.r.memory().store32(0x0880b000+4*i,0xff000000|(i+1)*0x20);f.words(w);f.en();if(f.s->run(100,1)!=Scheduler::Result::Complete)throw std::runtime_error("perspective draw: "+f.r.stop_reason());check(f.p32(4,0)==0x40&&f.p32(6,0)==0x60,"perspective-correct UV rather than affine");}
 for(unsigned bytes:{1u,2u}){F f;auto w=transform_words();w[2]=0x1200001c|(bytes<<7);const int values[3][3]={{-64,-64,0},{64,-64,0},{-64,64,0}};for(unsigned i=0;i<3;++i){auto p=vertex+i*(bytes==1?8:12);f.r.memory().store32(p,0xffff0000);for(unsigned j=0;j<3;++j){if(bytes==1)f.r.memory().store8(p+4+j,static_cast<unsigned>(values[i][j]));else f.r.memory().store16(p+4+2*j,static_cast<unsigned>(values[i][j]*256));}}finish(w);f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(2,2)==0xff0000&&f.p32(1,1)==0,"signed normalized fixed position");}
 {F f;f.vert3f(0,0xffffffff,0,0,0);f.words({0x10080000,0x01809000,0x1200019c,0x9d000200,0xd2000003,0xd5001c07,0x04000001,0x0f000000,0x0c000000});f.en();check(f.s->run(10,1)==Scheduler::Result::Complete&&f.p32(0,0)==0&&f.g->registers().world.written==0,"reset zero matrices clip point without writes");}
 // Sparse matrix streams set only the nonzero cells. Reset zero cells must
 // yield exactly the same pixels as uploading every cell.
 {F sparse,full;for(auto*f:{&sparse,&full}){f->vert3f(0,0xff0000ff,-1,-1,0);f->vert3f(1,0xff0000ff,1,-1,0);f->vert3f(2,0xff0000ff,-1,1,0);auto w=transform_words();
   if(f==&sparse){std::vector<unsigned> partial(w.begin(),w.begin()+6);unsigned slot=0,index=0;
    for(std::size_t i=6;i<w.size();++i){const auto op=w[i]>>24;if(op==0x3a||op==0x3c||op==0x3e){slot=op;index=0;continue;}if(slot&&op==slot+1){if(w[i]&0xffffff){partial.push_back(slot<<24|index);partial.push_back(w[i]);}++index;continue;}slot=0;partial.push_back(w[i]);}w=std::move(partial);}
   finish(w);f->words(w);f->en();check(f->s->run(100,1)==Scheduler::Result::Complete&&f->p32(1,1)==255,"sparse transform draw");}
  check(!sparse.g->registers().projection.complete()&&sparse.d->capture_rgba()==full.d->capture_rgba(),"sparse zero-reset matrix equals full upload");
  sparse.words({0x01809000,0x3a000000,0x3b7fc000,0x04030003,0x0f000000,0x0c000000});sparse.en();check(sparse.s->run(10,1)==Scheduler::Result::Fault&&sparse.p32(1,1)==255,"nonfinite matrix still faults before new writes");}
 // Positive screen-space winding survives CCW culling; reverse winding survives CW.
 for(unsigned mode=0;mode<2;++mode){F f;f.vert3f(0,0xff0000ff,-1,-1,0);f.vert3f(1,0xff0000ff,1,-1,0);f.vert3f(2,0xff0000ff,-1,1,0);auto w=transform_words();w.insert(w.end(),{0x1d000001,0x9b000000|mode});finish(w);f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(1,1)==(mode?255u:0u),"transformed cull orientation");}
 {F f;f.vert3f(0,0xff00ff00,-1,-1,0);f.vert3f(1,0xff00ff00,1,-1,0);f.vert3f(2,0xff00ff00,-1,1,0);f.vert3f(3,0xff00ff00,1,1,0);auto w=transform_words();w.insert(w.end(),{0x1d000001,0x9b000001,0x04040004,0x0f000000,0x0c000000});f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(1,1)==0xff00&&f.p32(6,6)==0xff00,"strip parity under culling");}
 // Directional diffuse and ambient, with actual generated native AOT submission.
 for(unsigned normal_type:{1u,2u,3u})for(unsigned reversed:{0u,1u}){F f;auto w=transform_words();w[2]=0x1200019c|(normal_type<<5);const unsigned normal_bytes=normal_type==3?4:normal_type,po=(4+3*normal_bytes+3)&~3u,stride=po+12;const float xyz[3][3]={{-1,-1,0},{1,-1,0},{-1,1,0}};for(unsigned i=0;i<3;++i){auto p=vertex+i*stride;f.r.memory().store32(p,0xff000080);for(unsigned k=0;k<3;++k){auto q=p+4+k*normal_bytes;float a=k==2?0.5f:0.f;if(normal_type==1)f.r.memory().store8(q,static_cast<unsigned>(a*128));else if(normal_type==2)f.r.memory().store16(q,static_cast<unsigned>(a*32768));else f.r.memory().store32(q,std::bit_cast<unsigned>(a));f.r.memory().store32(p+po+4*k,std::bit_cast<unsigned>(xyz[i][k]));}}
 w.insert(w.end(),{0x17000001,0x18000001,0x51000000|reversed,0x53000002,0x5500ff00,0x580000ff,0x5c008000,0x5d0000ff,0x5f000000,f24(0x65,1),0x900000ff});finish(w);f.words(w);
 auto elf=Elf32Image::from_file(argv[1]);ModuleLoader loader(f.r);loader.load("ge",elf,sha256_file(argv[1]),root);module_ge_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"lighting PRX link");AllegrexContext x{};x.pc=root;x.set_gpr(4,list);x.set_gpr(29,sp);x.set_gpr(31,0xfffffff0);f.s->adopt(x,32);
 if(f.s->run(100,8)!=Scheduler::Result::Complete)throw std::runtime_error("native lighting draw: "+f.r.stop_reason());check(f.p32(1,1)==(reversed?0x8000u:0x8080u),"normal decode, direction, material color and ambient");}
 {F f;auto w=transform_words();w.insert(w.end(),{0x17000001});finish(w);f.vert3f(0,0xffffffff,-1,-1,0);f.vert3f(1,0xffffffff,1,-1,0);f.vert3f(2,0xffffffff,-1,1,0);f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(1,1)==0,"initial missing normal uses zero carried normal");}
 // Specular secondary survives a black modulating texture; combined specular does not.
 for(unsigned separate:{0u,1u}){F f;auto w=transform_words();w[2]=0x120001ff;
 f.r.memory().store32(vertex+8,0xffffffff);f.r.memory().store32(vertex+20,std::bit_cast<unsigned>(1.f));f.r.memory().store32(0x0880b000,0xff000000);
 w.insert(w.end(),{0x17000001,0x18000001,0x1e000001,0x5700ff00,0x580000ff,0x5d0000ff,0x5e000000|separate,0x5f000001,f24(0x5b,4),f24(0x65,1),0x9100ff00,0xa080b000,0xa8080008,0xb8000000,0xc3000003,0xc9000100,f24(0x48,1),f24(0x49,1),0x04000001,0x0f000000,0x0c000000});f.words(w);f.en();if(f.s->run(100,1)!=Scheduler::Result::Complete)throw std::runtime_error("specular point: "+f.r.stop_reason());check(f.p32(4,4)==(separate?0xff00u:0u),"secondary color after texture modulation");}
 // Skeletal weighting: two translation matrices, 1/4 and 3/4 weights.
 for(unsigned wt:{1u,2u,3u}){F f;auto w=transform_words();w[2]=0x1200019c|(wt<<9)|(1<<14);auto wb=wt==3?4:wt,co=(2*wb+3)&~3u,st=co+16;const float xyz[3][3]={{-1,-1,0},{0,-1,0},{-1,0,0}};for(unsigned i=0;i<3;++i){auto p=vertex+i*st;for(unsigned j=0;j<2;++j){float a=j?0.75f:0.25f;auto q=p+j*wb;if(wt==1)f.r.memory().store8(q,static_cast<unsigned>(a*128));else if(wt==2)f.r.memory().store16(q,static_cast<unsigned>(a*32768));else f.r.memory().store32(q,std::bit_cast<unsigned>(a));}f.r.memory().store32(p+co,0xffff0000);for(unsigned j=0;j<3;++j)f.r.memory().store32(p+co+4+4*j,std::bit_cast<unsigned>(xyz[i][j]));}
 w.push_back(0x2a000000);for(float a:{1,0,0,0,1,0,0,0,1,0,0,0,1,0,0,0,1,0,0,0,1,1,0,0})w.push_back(f24(0x2b,a));finish(w);f.words(w);
 auto elf=Elf32Image::from_file(argv[1]);ModuleLoader loader(f.r);loader.load("ge",elf,sha256_file(argv[1]),root);module_ge_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"weighted PRX link");AllegrexContext x{};x.pc=root;x.set_gpr(4,list);x.set_gpr(29,sp);x.set_gpr(31,0xfffffff0);f.s->adopt(x,32);
 if(f.s->run(200,8)!=Scheduler::Result::Complete)throw std::runtime_error("native weighted draw: "+f.r.stop_reason());check(f.p32(3,0)==0xff0000&&f.p32(0,0)==0&&f.p32(7,0)==0,"weighted position and packed vertex stride");}
 // Projected rectangle endpoints, flat second color/depth, and scissor clipping.
 {F f;f.vert3f(0,0xff0000ff,-2,-0.5f,0);f.vert3f(1,0xff00ff00,0.5f,0.5f,0.5f);auto w=transform_words();w.insert(w.end(),{0x1d000001,0x9b000000,0x23000001,0xde000001,0x9e100000,0x9f000200,0x04060002,0x0f000000,0x0c000000});f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(0,2)==0xff00&&f.p32(5,5)==0xff00&&f.p32(6,5)==0&&f.r.memory().load16(0x04100000+2*(2*512))==250,"projected rectangle clip and flat second color/depth");
  f.vert3f(0,0xff0000ff,-2,-0.5f,0);f.vert3f(1,0xffff0000,-1.5f,0.5f,0);f.words({0x01809000,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(0,2)==0xff00,"fully outside rectangle discarded");}
 {F f;f.vert3f(0,0xffffffff,-0.5f,-0.5f,-1);f.vert3f(1,0xffffffff,0.5f,0.5f,1);auto w=transform_words(true);w.insert(w.end(),{0x04060002,0x0f000000,0x0c000000});f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(4,4)==0,"rectangle behind camera discarded");}
 {F f;constexpr unsigned tex=0x0880b000;f.r.memory().store32(tex,0xff0000ff);f.r.memory().store32(tex+4,0xff00ff00);f.r.memory().store32(tex+8,0xffff0000);f.r.memory().store32(tex+12,0xffffffff);
  // Project corners with different W. U is normalized and perspective-correct across X.
  f.vert3uv(0,0,0,-0.5f,-0.5f,1);f.vert3uv(1,1,1,1,1,2);auto w=transform_words(true);w[2]=0x1200019f;w.insert(w.end(),{0x1e000001,0xa080b000,0xa8080002,0xb8000101,0xc3000003,0xc9000103,f24(0x48,1),f24(0x49,1),0x04060002,0x0f000000,0x0c000000});f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(4,2)==0xff&&f.p32(5,2)==0xff00,"projected rectangle perspective U");}
 {F f;constexpr unsigned tex=0x0880b000;f.r.memory().store32(tex,0xff0000ff);f.r.memory().store32(tex+4,0xff00ff00);f.r.memory().store32(tex+8,0xffff0000);f.r.memory().store32(tex+12,0xffffffff);
  f.texvert(0,0,0,0xffffffff,0,2);f.texvert(1,2,2,0xffffffff,2,0);f.words({0x10080000,0x01809000,0x1280011e,0x9d000200,0xd2000003,0xd5000401,0x1e000001,0xa080b000,0xa8080002,0xb8000101,0xc3000003,0xc9000103,0x04060002,0x0f000000,0x0c000000});f.en();check(f.s->run(20,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff00&&f.p32(1,0)==0xffffff&&f.p32(0,1)==0xff&&f.p32(1,1)==0xff0000,"rotated rectangle swaps texture interpolation axes");}
 // Shade mapping operates on transformed normals even with lighting and
 // both selected lights disabled, and does not use direct UVs or UV offsets.
 {F f;auto w=transform_words();w[2]=0x120001fc;constexpr auto tex=0x0880b000u;
  for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x)f.r.memory().store32(tex+4*(y*4+x),0xff000000|(10*y+x+1));
  f.r.memory().store32(vertex,0xffffffff);for(unsigned j=0;j<3;++j){f.r.memory().store32(vertex+4+4*j,std::bit_cast<unsigned>(j==2?1.f:0.f));f.r.memory().store32(vertex+16+4*j,0);}
  w.insert(w.end(),{0x1e000001,0xa080b000,0xa8080004,0xb8000202,0xc3000003,0xc0000002,0xc1000201,0xc7000101,0xc9000103,f24(0x68,1),f24(0x69,1),f24(0x48,0),f24(0x49,0),f24(0x4a,99),f24(0x4b,99),0x04000001,0x0f000000,0x0c000000});
  f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(4,4)==24,"shade map directional lights, no lighting or UV field");
  f.words({0x01809000,0x51000001,0x04000001,0x0f000000,0x0c000000});f.en();check(f.s->run(30,1)==Scheduler::Result::Complete&&f.p32(4,4)==21,"shade map reversed normal");
  f.words({0x01809000,0x51000000,0x60000100,f24(0x66,0.5f),f24(0x68,1),0x61000200,f24(0x69,0.5f),f24(0x6b,-1),0x04000001,0x0f000000,0x0c000000});f.en();check(f.s->run(30,1)==Scheduler::Result::Complete&&f.p32(4,4)==4,"shade map positional lights use world translation");
  f.words({0x01809000,0x60000001,f24(0x66,1),f24(0x68,0),0x61000000,f24(0x69,1),f24(0x6b,0),0x04000001,0x0f000000,0x0c000000});f.en();check(f.s->run(30,1)==Scheduler::Result::Complete&&f.p32(4,4)==24,"shade map specular half-vector");
  f.words({0x01809000,0xc1000401,0x04000001,0x0f000000,0x0c000000});f.en();check(f.s->run(30,1)==Scheduler::Result::Fault&&f.p32(4,4)==24,"invalid shade selector faults before writes");}
 // Weighted normal is transformed by bone linear part; translations do not affect it.
 {F f;auto w=transform_words();w[2]=0x1200019c|(3<<5)|(3<<9);const float xyz[3][3]={{-1,-1,0},{1,-1,0},{-1,1,0}};for(unsigned i=0;i<3;++i){auto p=vertex+i*32;f.r.memory().store32(p,std::bit_cast<unsigned>(1.f));f.r.memory().store32(p+4,0xffffffff);for(unsigned j=0;j<3;++j){f.r.memory().store32(p+8+4*j,std::bit_cast<unsigned>(j==2?1.f:0.f));f.r.memory().store32(p+20+4*j,std::bit_cast<unsigned>(xyz[i][j]));}}w.push_back(0x2a000000);for(float a:{1,0,0,0,1,0,0,0,-1,0,0,0})w.push_back(f24(0x2b,a));w.insert(w.end(),{0x17000001,0x18000001,0x5600ff00,0x580000ff,0x5d0000ff,f24(0x65,-1),0x9000ff00});finish(w);f.words(w);f.en();check(f.s->run(200,1)==Scheduler::Result::Complete&&f.p32(1,1)==0xff00,"bone transformed normal drives lighting");}
 {F f;auto w=transform_words();w[2]=0x1200019c|(1<<9);f.r.memory().store8(vertex,128);f.r.memory().store32(vertex+4,0xffffffff);finish(w);f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(1,1)==0,"reset zero bone matrix produces degenerate triangle");
  f.words({0x01809000,0x2a000000,0x2b7fc000,0x04030003,0x0f000000,0x0c000000});f.en();check(f.s->run(100,1)==Scheduler::Result::Fault&&f.p32(1,1)==0,"nonfinite weighted matrix rejected before writes");}
 // A transformed point has a known world location and exact lighting vector.
 for(unsigned kind:{0x100u,0x200u,0x202u,2u})for(unsigned outside:{0u,1u}){F f;auto w=transform_words();w[2]=0x120001fc; // color + float normal + float position
 f.r.memory().store32(vertex,0xffffffff);f.r.memory().store32(vertex+12,std::bit_cast<unsigned>(1.f));
 w.insert(w.end(),{0x17000001,0x18000001,0x5500ff00,0x560000ff,0x580000ff,0x5d0000ff,0x5f000000|kind,0x8f00ff00,0x900000ff,f24(0x5b,2)});
 if(kind==2){w.insert(w.end(),{f24(0x63,3),f24(0x65,4)});}else{w.insert(w.end(),{f24(0x63,0.5f),f24(0x65,2),f24(0x7b,1),f24(0x7c,0.5f),f24(0x71,outside?-1.f:1.f),f24(0x87,2),f24(0x8b,0.5f)});}
 w.insert(w.end(),{0x04000001,0x0f000000,0x0c000000});f.words(w);f.en();if(f.s->run(100,1)!=Scheduler::Result::Complete)throw std::runtime_error("light mode draw: "+f.r.stop_reason());const auto expected=kind==2?0xffa3u:(kind&0x200)&&outside?0u:0x8080u;check(f.p32(4,4)==expected,"attenuation, spotlight cutoff and powered diffuse");}
 // A nonfinite spotlight parameter is rejected before writing the framebuffer.
 {F f;auto w=transform_words();w[2]=0x120001fc;f.r.memory().store32(vertex,0xffffffff);f.r.memory().store32(vertex+12,std::bit_cast<unsigned>(1.f));w.insert(w.end(),{0x17000001,0x18000001,0x5f000200,0x87000000,f24(0x8b,2),0x04000001,0x0f000000,0x0c000000});f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Fault&&f.p32(4,4)==0,"reject unsupported spotlight cutoff");}
 // Fog factors are based on transformed eye-space Z, not screen depth.
 {F f;auto w=transform_words();w.insert(w.end(),{0x1f000001,f24(0xcd,1),f24(0xce,0.5f),0xcfFF0000,0x04000003,0x0f000000,0x0c000000});f.vert3f(0,0xff0000ff,-0.5f,0,-1);f.vert3f(1,0xff0000ff,0,0,0);f.vert3f(2,0xff0000ff,0.5f,0,1);f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(2,4)==0xff0000&&f.p32(4,4)==0x7f0080&&f.p32(6,4)==0xff,"transformed fog endpoints and midpoint");}
 {F f;auto w=transform_words();w.insert(w.end(),{0x1f000001,f24(0xcd,1),f24(0xce,0.5f),0xcfff0000,0x50000000});finish(w);f.vert3f(0,0xff0000ff,-1,-1,-1);f.vert3f(1,0xff0000ff,1,-1,1);f.vert3f(2,0xff0000ff,-1,1,-1);f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(4,0)==0x70008f,"fog interpolates independently of flat vertex color");}
 {F f;f.vert(0,0xff0000ff,2,2);f.words({0x10080000,0x01809000,0x1280011c,0x9d000200,0xd2000003,0xd5001c07,0x1f000001,0xcfff0000,0x04000001,0x0f000000,0x0c000000});f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(2,2)==0xff,"through coordinates ignore transformed fog");}
 // Fog follows texturing and preserves source alpha. The color test sees the fogged result.
 {F f;auto w=transform_words();w[2]=0x1200019f;f.vert3uv(0,0,0,0,0,0);f.r.memory().store32(0x0880b000,0x800000ff);w.insert(w.end(),{0x1e000001,0xa080b000,0xa8080001,0xb8000000,0xc3000003,0xc9000103,f24(0x48,1),f24(0x49,1),0x1f000001,f24(0xcd,1),f24(0xce,0.5f),0xcfff0000,0x22000001,0xdbff8002,0x27000001,0xd8000002,0xd97f0080,0xdaffffff,0x04000001,0x0f000000,0x0c000000});f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(4,4)==0x7f0080,"fog follows texture combine, preserves alpha, precedes color test");}
 {F f;auto w=transform_words();w.insert(w.end(),{0x1f000001,0xcd7f8000,f24(0xce,1),0xcfff0000,0x04000001,0x0f000000,0x0c000000});f.vert3f(0,0xffffffff,0,0,0);f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Fault&&f.p32(4,4)==0,"nonfinite fog explicitly rejected before writes");}
 // Clipped triangles retain the original screen-space fog plane; projection Z is not eye Z.
 {F f;auto w=transform_words();w.insert(w.end(),{0x1f000001,f24(0xcd,1),f24(0xce,0.5f),0xcfff0000,0x50000000});finish(w);f.vert3f(0,0xff0000ff,-2,-1,-1);f.vert3f(1,0xff0000ff,0,-1,1);f.vert3f(2,0xff0000ff,0,1,1);f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(0,1)==0x70008f,"clipped triangle retains interpolated fog plane");}
 {F f;auto w=transform_words();w.push_back(0x3c000000);for(float x:{1.f,0.f,0.f,0.f,1.f,0.f,0.f,0.f,1.f,-0.5f,0.f,0.5f})w.push_back(f24(0x3d,x));w.push_back(0x3e000000);for(float x:{1.f,0.f,0.f,0.f,0.f,1.f,0.f,0.f,0.f,0.f,1.f,0.f,0.f,0.f,-0.5f,1.f})w.push_back(f24(0x3f,x));w.insert(w.end(),{0x1f000001,f24(0xcd,1),f24(0xce,0.5f),0xcfff0000,0x04000001,0x0f000000,0x0c000000});f.vert3f(0,0xff0000ff,0,0,0);f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(4,4)==0x3f00c0,"fog uses eye-space depth rather than projection depth");}
 // Matrix projection uses source attributes, not the direct UV scale/offset.
 {F f;auto w=transform_words();w.push_back(0x40000000);for(float a:{1.f,0.f,0.f,0.f,0.f,0.f,0.f,0.f,0.f,1.f,0.f,2.f})w.push_back(f24(0x41,a));w.insert(w.end(),{0x1e000001,0xc0000001,0xa080b000,0xa8080004,0xb8000002,0xc3000003,0xc9000103,f24(0x48,99),f24(0x4a,99),0x04000003,0x0f000000,0x0c000000});for(unsigned i=0;i<4;++i)f.r.memory().store32(0x0880b000+4*i,0xff000000|(i+1)*0x20);f.vert3f(0,0xffffffff,-0.5f,0,0);f.vert3f(1,0xffffffff,0,0,0);f.vert3f(2,0xffffffff,0.5f,0,0);f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(2,4)==0x40&&f.p32(4,4)==0x60&&f.p32(6,4)==0x80,"position texture projection, homogeneous Q and ignored direct UV registers");}
 {F f;auto w=transform_words();w.push_back(0x40000000);for(float a:{0.f,0.f,0.5f,0.f,0.f,0.f,0.f,0.f,0.f,1.f,0.f,1.5f})w.push_back(f24(0x41,a));w.insert(w.end(),{0x1e000001,0xc0000001,0xa080b000,0xa8080004,0xb8000002,0xc3000003,0xc9000103});finish(w);for(unsigned i=0;i<4;++i)f.r.memory().store32(0x0880b000+4*i,0xff000000|(i+1)*0x20);f.vert3f(0,0xffffffff,-1,-1,0);f.vert3f(1,0xffffffff,1,-1,0);f.vert3f(2,0xffffffff,-1,1,0);f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(3,0)==0x60,"interpolate homogeneous S/T/Q before division");}
 {F f;auto w=transform_words();w[2]=0x1200019f;w.push_back(0x40000000);for(float a:{2.f,0.f,0.f,0.f,1.f,0.f,0.f,0.f,0.f,0.f,0.f,1.f})w.push_back(f24(0x41,a));w.insert(w.end(),{0x1e000001,0xc0000101,0xa080b000,0xa8080004,0xb8000002,0xc3000003,0xc9000103,f24(0x48,99),f24(0x4a,99),0x04000001,0x0f000000,0x0c000000});for(unsigned i=0;i<4;++i)f.r.memory().store32(0x0880b000+4*i,0xff000000|(i+1)*0x20);f.vert3uv(0,0.25f,0,0,0,0);f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(4,4)==0x60,"UV source texture projection");}
 for(unsigned mode:{2u,3u})for(unsigned reverse:{0u,1u}){F f;auto w=transform_words();w[2]=0x120001fc;f.r.memory().store32(vertex,0xffffffff);for(unsigned i=0;i<6;++i)f.r.memory().store32(vertex+4+4*i,std::bit_cast<unsigned>(i==0?0.5f:0.f));w.push_back(0x40000000);for(float a:{0.25f,0.f,0.f,0.f,0.f,0.f,0.f,0.f,0.f,0.5f,0.f,1.f})w.push_back(f24(0x41,a));w.insert(w.end(),{0x1e000001,0xc0000001|(mode<<8),0x51000000|reverse,0xa080b000,0xa8080004,0xb8000002,0xc3000003,0xc9000103,0x04000001,0x0f000000,0x0c000000});for(unsigned i=0;i<4;++i)f.r.memory().store32(0x0880b000+4*i,0xff000000|(i+1)*0x20);f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(4,4)==(reverse?0x40u:mode==2?0x80u:0x60u),"normal source projection normalized/raw and reversed");}
 {F f;auto w=transform_words();w.push_back(0x40000000);for(unsigned i=0;i<12;++i)w.push_back(f24(0x41,0));w.insert(w.end(),{0x1e000001,0xc0000001,0xa080b000,0xa8080001,0xb8000000,0xc3000003,0xc9000103,0x04000001,0x0f000000,0x0c000000});f.vert3f(0,0xffffffff,0,0,0);f.words(w);f.en();check(f.s->run(100,1)==Scheduler::Result::Fault&&f.p32(4,4)==0,"zero projection Q faults before writes");}
 // Projective rectangle homogeneous division: use a UV-source matrix to
 // independently control endpoint S,T,Q. The 4x4 texture encodes its coordinates.
 for(bool rotated:{false,true})for(bool reversed:{false,true}){F f;auto w=transform_words();w[2]=0x1200019f;
  w.push_back(0x40000000);for(float a:{1.25f,0.f,1.f,0.f,1.f,0.f,0.f,0.f,0.f,0.25f,0.25f,1.f})w.push_back(f24(0x41,a));
  w.insert(w.end(),{0x1e000001,0xc0000101,0xa080b000,0xa8080004,0xb8000202,0xc3000003,0xc9000103,0xc7000101,0x04060002,0x0f000000,0x0c000000});
  for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x)f.r.memory().store32(0x0880b000+4*(y*4+x),0xff000000|(10*y+x+1));
  f.vert3uv(reversed?1:0,0,0,-0.5f,rotated?0.5f:-0.5f,0);f.vert3uv(reversed?0:1,1,1,0.5f,rotated?-0.5f:0.5f,0);f.words(w);f.en();
  if(f.s->run(100,1)!=Scheduler::Result::Complete)throw std::runtime_error("projective rectangle: "+f.r.stop_reason());
  check(f.p32(2,rotated?5:2)==12&&f.p32(5,rotated?2:5)==23&&f.p32(1,2)==0&&f.p32(6,5)==0,"projective rectangle axis and homogeneous Q");
  check(f.p32(5,rotated?5:2)==(rotated?32u:3u)&&f.p32(2,rotated?2:5)==(rotated?3u:32u),"projective rectangle cross-axis Q follows S");}
 // Positive endpoints can still yield an excessive mixed-corner T/Q.
 {F f;auto w=transform_words();w[2]=0x1200019f;w.push_back(0x40000000);for(float a:{0.f,0.f,1.f,0.f,2.f,0.f,0.f,0.f,0.f,0.f,0.f,1.f/1048576})w.push_back(f24(0x41,a));
  w.insert(w.end(),{0x1e000001,0xc0000101,0xa080b000,0xa8080001,0xb8000000,0xc3000003,0xc9000103,0x04060002,0x0f000000,0x0c000000});
  f.r.memory().store32(0x0880b000,0xffffffff);f.vert3uv(0,0,0,-0.5f,-0.5f,0);f.vert3uv(1,1,1,0.5f,0.5f,0);f.words(w);f.en();
  check(f.s->run(100,1)==Scheduler::Result::Fault&&f.r.stop_reason().find("mixed texture coordinate")!=std::string::npos&&f.p32(3,3)==0,"projective rectangle rejects excessive mixed corner before writes");}
 // Through-mode rectangles never require the inactive projection matrix.
 {F f;f.r.memory().store32(0x0880b000,0xff0000ff);f.texvert(0,0,0,0xffffffff,0,0);f.texvert(1,1,1,0xffffffff,1,1);
  f.words({0x10080000,0x01809000,0x1280011e,0x9d000200,0xd2000003,0xd5000000,0x1e000001,0xc0000001,0xa080b000,0xa8080001,0xb8000000,0xc3000003,0xc9000103,0x04060002,0x0f000000,0x0c000000});f.en();
  check(f.s->run(100,1)==Scheduler::Result::Complete&&f.p32(0,0)==0xff,"through rectangle ignores texture projection state");}
 // A later invalid projective rectangle must reject the entire draw before
 // the first valid rectangle can write color or depth.
 {F f;auto w=transform_words(true);w[2]=0x1200019f;w.push_back(0x40000000);for(float a:{1,0,0,0,1,0,0,0,0,0,0,1})w.push_back(f24(0x41,a));
  w.insert(w.end(),{0x1e000001,0xc0000101,0xa080b000,0xa8080001,0xb8000000,0xc3000003,0xc9000103,0x04060004,0x0f000000,0x0c000000});
  f.r.memory().store32(0x0880b000,0xffffffff);f.vert3uv(0,0,0,-0.5f,-0.5f,1);f.vert3uv(1,1,1,0.5f,0.5f,1);f.vert3uv(2,0,0,-0.5f,-0.5f,1);f.vert3uv(3,1,1,1,1,2);f.words(w);f.en();
  check(f.s->run(100,1)==Scheduler::Result::Fault&&f.r.stop_reason().find("varying clip W or fog")!=std::string::npos&&f.p32(3,3)==0,"projective rectangle preflight rejects varying W before writes");}
 std::cout<<"Native GE sprite, EDRAM/LCD scanout, indexed gouraud triangle, scissor, packed color/stencil clear and unsupported-state guard, direct textures, filtering, alpha/depth order, CLUT loading, swizzle, framebuffer blend/stencil/color tests passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
