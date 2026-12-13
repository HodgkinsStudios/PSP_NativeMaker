#include "../tools/x11_scanout.hpp"
#include <chrono>
#include <iostream>
#include <random>
#include <vector>
using namespace nm_host_tools;
namespace {
void check(bool x,const char*m){if(!x)throw std::runtime_error(m);}
void reference(const std::uint8_t* src,char* dst,std::size_t stride,unsigned w,unsigned h,const X11ColorLut&lut){
    std::array<unsigned,1920> xmap{};for(unsigned x=0;x<w;++x)xmap[x]=4*(x*480/w);
    for(unsigned y=0;y<h;++y){const auto*row=src+(y*272/h*480)*4;auto*d=dst+y*stride;for(unsigned x=0;x<w;++x){const auto*p=row+xmap[x];const std::uint32_t v=lut[0][p[0]]|lut[1][p[1]]|lut[2][p[2]];std::memcpy(d+4*x,&v,4);}}
}
}
int main(){try{
    std::mt19937 rng(83);std::vector<std::uint8_t> src(480*272*4);for(auto&x:src)x=rng();X11ColorLut lut{};unsigned cases=0;
    for(unsigned visual=0;visual<3;++visual){for(unsigned i=0;i<256;++i){lut[0][i]=(visual==1?i>>3:i)<<(visual==1?11:visual==2?0:16);lut[1][i]=(visual==1?i>>2:i)<<(visual==1?5:8);lut[2][i]=(visual==1?i>>3:i)<<(visual==2?16:0);}for(unsigned scale=1;scale<=4;++scale)for(unsigned pad:{0,4,32}){unsigned w=480*scale,h=272*scale;std::size_t pitch=w*4+pad;std::vector<char>a(pitch*h,'X'),b=a;reference(src.data(),a.data(),pitch,w,h,lut);check(x11_try_integer_scale(src.data(),b.data(),pitch,w,h,lut),"eligible");check(a==b,"exact visual/stride parity");++cases;}}
    std::vector<char> rejected(100,'X'),untouched=rejected;check(!x11_try_integer_scale(src.data(),rejected.data(),100,481,272,lut)&&rejected==untouched,"fractional fallback untouched");check(!x11_try_integer_scale(src.data(),rejected.data(),100,480,272,lut)&&rejected==untouched,"short stride untouched");
    unsigned w=960,h=544;std::size_t pitch=w*4;std::vector<char>a(pitch*h),b=a;
    auto bench=[&](bool fast){auto start=std::chrono::steady_clock::now();for(unsigned i=0;i<120;++i){src[0]=i;if(fast)x11_try_integer_scale(src.data(),b.data(),pitch,w,h,lut);else reference(src.data(),a.data(),pitch,w,h,lut);}return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();};
    for(unsigned i=0;i<3;++i){double d,r;if(i&1){d=bench(true);r=bench(false);}else{r=bench(false);d=bench(true);}check(a==b,"benchmark pixel parity");std::cout<<"x11_pair reference_ms="<<r<<" integer_ms="<<d<<'\n';}std::cout<<"X11 exact pixel/padding cases="<<cases<<"\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
