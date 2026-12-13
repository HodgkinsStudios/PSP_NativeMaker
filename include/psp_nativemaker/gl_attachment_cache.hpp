#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#include <stdexcept>
namespace psp_nativemaker {
// Clean attachment mirror, not guest ownership. Only successful synchronous
// readback publishes bytes. Every input compares exactly, regardless of alias.
class GlAttachmentCache {
public:
    struct Rect { unsigned x,y,w,h; };
    struct Plan { std::vector<Rect> uploads; std::uint64_t pixels{}; };
    explicit GlAttachmentCache(unsigned side=1024,unsigned bytes=4):side_(side),bytes_(bytes),data_(std::size_t(side)*side*bytes),known_(std::size_t(side)*side) {}
    void invalidate() noexcept {std::fill(known_.begin(),known_.end(),0);}
    Plan plan(Rect r,std::span<const std::uint8_t> pixels,unsigned max_calls=8) const {
        validate(r,pixels.size()); Plan p;
        auto full=[&]{return Plan{{r},std::uint64_t(r.w)*r.h};};
        if(!max_calls)return full();
        std::vector<std::size_t> previous,current;
        for(unsigned y=0;y<r.h;++y){
            current.clear();unsigned begin=0,end=0;
            auto flush=[&]{
                if(begin==end)return;
                Rect s{r.x+begin,r.y+y,end-begin,1};
                auto it=std::find_if(previous.begin(),previous.end(),[&](auto i){const auto&a=p.uploads[i];return a.x==s.x&&a.w==s.w&&a.y+a.h==s.y;});
                if(it!=previous.end()){++p.uploads[*it].h;current.push_back(*it);}else{current.push_back(p.uploads.size());p.uploads.push_back(s);}
                p.pixels+=s.w;
            };
            for(unsigned x=0;x<r.w;){
                unsigned n=std::min(32u-(r.x+x)%32,r.w-x);
                const auto dst=std::size_t(r.y+y)*side_+r.x+x,src=std::size_t(y)*r.w+x;
                bool equal=std::memchr(known_.data()+dst,0,n)==nullptr&&std::memcmp(data_.data()+dst*bytes_,pixels.data()+src*bytes_,std::size_t(n)*bytes_)==0;
                if(!equal){if(begin==end)begin=x;end=x+n;}else if(begin!=end){flush();begin=end=0;}
                x+=n;
            }
            flush();if(p.uploads.size()>max_calls)return full();previous.swap(current);
        }
        return p;
    }
    void publish(Rect r,std::span<const std::uint8_t> pixels){
        validate(r,pixels.size());for(unsigned y=0;y<r.h;++y){const auto dst=std::size_t(r.y+y)*side_+r.x;std::memcpy(data_.data()+dst*bytes_,pixels.data()+std::size_t(y)*r.w*bytes_,std::size_t(r.w)*bytes_);std::memset(known_.data()+dst,1,r.w);}
    }
private:
    void validate(Rect r,std::size_t n)const {if(!r.w||!r.h||r.x>=side_||r.y>=side_||r.w>side_-r.x||r.h>side_-r.y||n!=std::size_t(r.w)*r.h*bytes_)throw std::invalid_argument("attachment cache rectangle");}
    unsigned side_,bytes_;std::vector<std::uint8_t> data_,known_;
};
}
