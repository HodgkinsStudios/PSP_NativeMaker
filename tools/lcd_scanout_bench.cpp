// Asset-free microbenchmark for direct caller-buffer scanout. Run against a
// Release libpsp_nativemaker_runtime and libpsprecomp_core. The legacy path
// models NM073's vector-returning RGBA8888 capture followed by host-table copy.
#include "psp_nativemaker/display.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <vector>
using namespace psp_nativemaker;
using namespace psprecomp;
std::vector<std::uint8_t> legacy8888(GuestMemory&m,FrameBuffer fb){
    std::vector<std::uint8_t> image(480*272*4,0);for(std::size_t i=3;i<image.size();i+=4)image[i]=255;
    std::vector<std::uint8_t> row(480*4);
    for(unsigned y=0;y<272;++y){m.copy_out(fb.address+y*fb.stride*4,row);for(unsigned x=0;x<480;++x){auto p=&image[(y*480+x)*4],q=&row[x*4];p[0]=q[0];p[1]=q[1];p[2]=q[2];}}
    return image;
}
int main(){Runtime r;auto clock=install_system_clock(r);auto sync=install_sync_objects(r);auto sched=install_scheduler(r,clock,sync,0x08900000,0x08910000);auto display=install_display(r,clock,sched);auto fb=display->framebuffer();for(unsigned y=0;y<272;++y)for(unsigned x=0;x<480;++x)r.memory().store32(fb.address+4*(y*fb.stride+x),0x7f000000u|(x*313u+y*713u));
    std::vector<std::uint8_t> output(Display::rgba_bytes);auto expected=legacy8888(r.memory(),fb);display->capture_rgba(output);if(output!=expected)return 1;
    constexpr unsigned N=500;std::vector<double> old,now;volatile unsigned guard=0;
    auto measure=[&](bool direct){auto start=std::chrono::steady_clock::now();for(unsigned i=0;i<N;++i){if(direct)display->capture_rgba(output);else{auto frame=legacy8888(r.memory(),fb);std::copy(frame.begin(),frame.end(),output.begin());}guard=guard+output[(i*1719)%output.size()];}auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();if(output!=expected)throw std::runtime_error("scanout mismatch");return elapsed;};
    for(unsigned i=0;i<5;++i){if(i&1){now.push_back(measure(true));old.push_back(measure(false));}else{old.push_back(measure(false));now.push_back(measure(true));}std::cout<<"pair "<<i+1<<" legacy_ms="<<old.back()<<" direct_ms="<<now.back()<<" frames="<<N<<"\n";}
    std::sort(old.begin(),old.end());std::sort(now.begin(),now.end());std::cout<<"median legacy_ms="<<old[2]<<" direct_ms="<<now[2]<<" ratio="<<old[2]/now[2]<<" exact_RGBA=1 guard="<<guard<<"\n";
}
