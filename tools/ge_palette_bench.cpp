// Original synthetic indexed-texture diagnostic. No commercial data.
#include "psp_nativemaker/software_ge.hpp"
#include "psprecomp/sha256.hpp"
#include <charconv>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <vector>
int main(int argc,char**argv){try{
    unsigned draws=50;if(argc>3)throw std::invalid_argument("usage: ge_palette_bench [draws] [strip|tiny]");const bool strip=argc==3&&std::string_view(argv[2])=="strip",tiny=argc==3&&std::string_view(argv[2])=="tiny";if(argc==3&&!strip&&!tiny)throw std::invalid_argument("unknown benchmark mode");
    if(argc>=2){const std::string_view v(argv[1]);auto [end,err]=std::from_chars(v.data(),v.data()+v.size(),draws);if(err!=std::errc{}||end!=v.data()+v.size()||draws==0||draws>1000)throw std::invalid_argument("draw count must be 1..1000");}
    psprecomp::Runtime rt;auto&m=rt.memory();psp_nativemaker::SoftwareGe ge;psp_nativemaker::GeRegisters r;
    constexpr unsigned vertex=0x08809000,tex=0x08810000,fb=0x04000000;
    auto set=[&](unsigned op,unsigned data){r.command[op]=(op<<24)|data;};
    set(0x12,0x80011e);set(0x9d,512);set(0xd2,3);set(0xd5,479|(271<<10));set(0x1e,1);
    set(0xa0,tex&0xffffff);set(0xa8,0x80000|512);set(0xb8,0x0909);set(0xc3,5);set(0xc5,0xff03);set(0xc6,0x101);set(0xc9,0x103);
    for(unsigned i=0;i<256;++i){r.palette[4*i]=static_cast<std::uint8_t>(i);r.palette[4*i+1]=static_cast<std::uint8_t>(255-i);r.palette[4*i+2]=static_cast<std::uint8_t>(i*13);r.palette[4*i+3]=255;}r.palette_loaded=1024;
    std::vector<std::uint8_t> pixels(512*512);for(unsigned y=0;y<512;++y)for(unsigned x=0;x<512;++x)pixels[y*512+x]=static_cast<std::uint8_t>(x*7+y*11);m.copy_in(tex,pixels);
    auto v=[&](unsigned i,unsigned u,unsigned vv,unsigned x,unsigned y){auto a=vertex+i*16;m.store16(a,u);m.store16(a+2,vv);m.store32(a+4,0xffffffff);m.store16(a+8,x);m.store16(a+10,y);m.store16(a+12,0);};v(0,0,0,0,0);if(strip){v(1,512,0,480,0);v(2,0,512,0,272);v(3,512,512,480,272);set(0x50,1);}else if(tiny)v(1,1,1,1,1);else v(1,512,512,480,272);
    // Same initialized framebuffer and draw count for every run.
    const auto start=std::chrono::steady_clock::now();for(unsigned i=0;i<draws;++i){r.vertex=vertex;ge.draw(m,r,strip?4:6,strip?4:2);}const auto stop=std::chrono::steady_clock::now();
    std::vector<std::uint8_t> out(512*272*4);m.copy_out(fb,out);std::cout<<"mode="<<(strip?"strip":tiny?"tiny":"sprite")<<" draws="<<draws<<" elapsed_s="<<std::chrono::duration<double>(stop-start).count()<<" framebuffer_sha256="<<psprecomp::sha256_bytes(out.data(),out.size())<<'\n';return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 2;}}
