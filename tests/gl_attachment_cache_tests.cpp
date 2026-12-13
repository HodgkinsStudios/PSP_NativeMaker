#include "psp_nativemaker/gl_attachment_cache.hpp"
#include <iostream>
#include <random>
#include <stdexcept>
using namespace psp_nativemaker;
void check(bool v,const char*m){if(!v)throw std::runtime_error(m);}
int main(){try{
    std::mt19937 rng(9302);constexpr unsigned S=96;
    for(unsigned B:{2u,4u}){
        GlAttachmentCache cache(S,B);std::vector<std::uint8_t> gpu(S*S*B,0x42),guest(gpu.size(),0x73);
        auto pixels=[&](GlAttachmentCache::Rect r){std::vector<std::uint8_t> v(r.w*r.h*B);for(unsigned y=0;y<r.h;++y)std::copy_n(guest.data()+((r.y+y)*S+r.x)*B,r.w*B,v.data()+y*r.w*B);return v;};
        auto sync=[&](GlAttachmentCache::Rect r,unsigned max_calls=8){auto v=pixels(r);auto p=cache.plan(r,v,max_calls);std::uint64_t count=0;for(auto a:p.uploads){check(a.x>=r.x&&a.y>=r.y&&a.x+a.w<=r.x+r.w&&a.y+a.h<=r.y+r.h,"out of bounds");for(unsigned y=0;y<a.h;++y)std::copy_n(v.data()+((a.y-r.y+y)*r.w+a.x-r.x)*B,a.w*B,gpu.data()+((a.y+y)*S+a.x)*B);count+=std::uint64_t(a.w)*a.h;}check(count==p.pixels&&count<=std::uint64_t(r.w)*r.h,"pixel accounting");check(p.uploads.size()<=std::max(1u,max_calls),"call cap");for(unsigned y=0;y<r.h;++y)check(std::equal(v.data()+y*r.w*B,v.data()+(y+1)*r.w*B,gpu.data()+((r.y+y)*S+r.x)*B),"stale GPU bytes");cache.publish(r,v);return p.pixels;};
        check(sync({0,0,S,S})==S*S,"unknown bytes");check(sync({5,7,51,63})==0,"overlapping rectangle skip");guest[(17*S+35)*B]^=0x55;check(sync({5,7,51,63})==24,"one changed row segment");check(sync({5,7,51,63})==0,"changed row now clean");
        for(unsigned i=0;i<5000;++i){unsigned x=rng()%S,y=rng()%S,w=1+rng()%(S-x),h=1+rng()%(S-y);GlAttachmentCache::Rect r{x,y,w,h};if(i%11==0){cache.invalidate();std::fill(gpu.begin(),gpu.end(),0x94);}for(unsigned j=0;j<i%13;++j)guest[((y+rng()%h)*S+x+rng()%w)*B+rng()%B]^=std::uint8_t(1+rng()%255);sync(r,i%9); // simulate successful GPU writes and exact readback publication
            for(unsigned j=0;j<i%7;++j){auto off=((y+rng()%h)*S+x+rng()%w)*B+rng()%B;gpu[off]=guest[off]=std::uint8_t(rng());}cache.publish(r,pixels(r));}
        bool invalid=false;try{cache.plan({S,0,1,1},{});}catch(const std::invalid_argument&){invalid=true;}check(invalid,"invalid rect accepted");
    }
    std::cout<<"clean attachment cache exact randomized transactions=10000\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
