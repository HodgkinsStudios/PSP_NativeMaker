#pragma once
#include "psp_nativemaker/gl_compute_raster.hpp"
#include "psprecomp/guest_memory.hpp"
#include <bit>
#include <cmath>
#include <vector>
#include <optional>
namespace psp_nativemaker {
// Experimental exclusive bridge. GuestMemory
// must outlive the session and access must be serialized on its GL thread.
// The memory callback owns the device, including after failed destructor
// synchronization, so failure cannot leave a dangling device readback.
class GlEdramDrawSession {
    struct Owner {
        std::shared_ptr<GlComputeRaster> device;
        std::shared_ptr<const int> identity;
        void operator()(std::uint32_t at,std::span<std::uint8_t> out)const {device->read_edram_pages(at,out);}
    };
    psprecomp::GuestMemory& memory_;
    std::shared_ptr<GlComputeRaster> device_;
    std::shared_ptr<const int> identity_;
    bool closed_{};
    bool owns()const noexcept {
        const auto* cb=memory_.edram_owner_target<Owner>();
        return cb&&cb->device==device_&&cb->identity==identity_;
    }
public:
    explicit GlEdramDrawSession(psprecomp::GuestMemory& memory):GlEdramDrawSession(memory,std::make_shared<GlComputeRaster>()){}
    GlEdramDrawSession(psprecomp::GuestMemory& memory,std::shared_ptr<GlComputeRaster> device):memory_(memory),device_(std::move(device)){
        if(!device_)throw std::invalid_argument("null EDRAM draw device");
        if constexpr(std::endian::native!=std::endian::little)throw GlUnavailable("physical color requires little endian host");
        if(!device_->physical_owner_token_.expired())throw std::logic_error("GL physical store already owned");
        identity_=std::make_shared<const int>(0);
        device_->physical_owner_token_=identity_;
        memory_.attach_edram_owner(Owner{device_,identity_});
    }
    GlEdramDrawSession(const GlEdramDrawSession&)=delete;
    GlEdramDrawSession& operator=(const GlEdramDrawSession&)=delete;
    ~GlEdramDrawSession()noexcept{try{close();}catch(...){/* callback retains device; reads fail closed */}}
    void close(){if(closed_)return;if(owns()){memory_.synchronize_edram_coalesced();memory_.detach_edram_owner();}closed_=true;identity_.reset();}
    bool owns_memory(const psprecomp::GuestMemory& memory)const noexcept{return &memory==&memory_&&!closed_&&owns();}
    auto page_stats()const noexcept{return device_->page_store_stats();}
    auto raster_stats()const noexcept{return device_->stats();}
    struct DepthTarget {std::uint32_t address,stride;};
    // address is the first pixel of the rectangle (not surface origin), stride
    // is bytes between rows. No physical mirror crossing within this layout.
    // False means unsupported before any reservation or mutation; exceptions
    // are faults and must not be treated as safe software replay.
    bool draw(std::uint32_t address,std::uint32_t stride,const std::array<std::uint32_t,80>& p,std::span<const double> vertices,std::optional<DepthTarget> depth={},
              std::span<const std::uint32_t> decoded_texture={}){
        using M=psprecomp::GuestMemory;
        if(closed_||!owns())throw std::logic_error("EDRAM draw session not current owner");
        const auto c=M::canonical(address);
        if(c<M::kVramPhysicalBase||c-M::kVramPhysicalBase>=M::kVramAddressSpan||
           p[0]>1023||p[1]>1023||!p[2]||!p[3]||p[2]>1024-p[0]||p[3]>1024-p[1]||
           !p[4]||p[4]>128||vertices.size()!=p[4]*42u||std::uint64_t(p[2])*p[3]*p[4]>8u*1024u*1024u||
           p[6]!=3||p[8]>1||p[9]>1||((p[8]||p[9])!=bool(depth))||p[74]||p[75]||p[76]||p[79]||
           (p[33]&&p[40]!=8)||address%4||stride%4||stride<std::uint64_t(p[2])*4)return false;
        const auto offset=(c-M::kVramPhysicalBase)&(M::kVramSize-1);
        const auto span=std::uint64_t(p[3]-1)*stride+std::uint64_t(p[2])*4;
        if(span>M::kVramSize-offset||!memory_.contains(address,static_cast<std::size_t>(span)))return false;
        for(auto v:vertices)if(!std::isfinite(v))return false;
        // Same bounded decoded-mip layout as the original compute backend.
        // The caller resolves guest texture/CLUT feedback before invocation;
        // this bridge does not fetch guest memory while a reservation lives.
        if(p[11]>512||p[12]>512||(p[11]==0)!=(p[12]==0)||
           (p[11]&&(p[11]&(p[11]-1)))||(p[12]&&(p[12]&(p[12]-1)))||
           p[50]>8||p[51]>7||p[51]==2||p[51]==3||p[52]>3||p[53]>1||p[14]>1||(p[11]==0)!=(p[50]==0))return false;
        std::uint64_t texels=0;
        for(unsigned i=0;i<p[50];++i){const auto w=p[58+2*i]&65535u,h=p[58+2*i]>>16;
            if(!w||!h||w>512||h>512||(w&(w-1))||(h&(h-1))||p[59+2*i]!=texels||(i==0&&(w!=p[11]||h!=p[12])))return false;
            texels+=std::uint64_t(w)*h;}
        if(texels>512u*512u*2u||decoded_texture.size()!=texels)return false;
        if(texels){
            // Conservative domain for the shader's perspective division and
            // integer texel-coordinate conversion. Unbounded cases decline.
            for(std::size_t i=0;i<vertices.size();i+=14){const auto q=vertices[i+5];
                if(q<1e-12||q>1e12||std::abs(vertices[i+3]/q)>1e6||std::abs(vertices[i+4]/q)>1e6)return false;}
            if(p[53])for(unsigned i:{54u,56u})if(!std::isfinite(std::bit_cast<double>(std::uint64_t(p[i])|(std::uint64_t(p[i+1])<<32))))return false;
        }
        // Snapshot before reservation, so no guest pointer can be dereferenced
        // while CPU EDRAM access is excluded. No-texture shader gets one dummy.
        std::vector<std::uint32_t> texture;
        if(texels)texture.assign(decoded_texture.begin(),decoded_texture.end());else texture.push_back(0);
        std::uint32_t zoffset=0,zstride=0;
        if(depth){
            const auto zc=M::canonical(depth->address);
            if(zc<M::kVramPhysicalBase||zc-M::kVramPhysicalBase>=M::kVramAddressSpan||depth->address%2||depth->stride%2||depth->stride<std::uint64_t(p[2])*2)return false;
            zoffset=(zc-M::kVramPhysicalBase)&(M::kVramSize-1);zstride=depth->stride;
            const auto zspan=std::uint64_t(p[3]-1)*zstride+std::uint64_t(p[2])*2;
            if(zspan>M::kVramSize-zoffset||!memory_.contains(depth->address,static_cast<std::size_t>(zspan)))return false;
            // The physical uint touched by a depth halfword must not overlap
            // a color word, even for an alias or a gap in the strided target.
            const auto zlo=std::uint64_t(zoffset)&~std::uint64_t(3),zhi=(std::uint64_t(zoffset)+zspan+3)&~std::uint64_t(3);
            if(offset<zhi&&zlo<std::uint64_t(offset)+span)return false;
        }
        std::vector<M::EdramRange> rows,writes;rows.reserve(p[3]*(depth?2u:1u));writes.reserve(p[3]*(p[9]?2u:1u));
        for(unsigned y=0;y<p[3];++y){rows.push_back({address+y*stride,std::size_t(p[2])*4});writes.push_back(rows.back());
            if(depth){const auto start=depth->address+y*zstride,lo=start&~3u;const auto end=(std::uint64_t(start)+std::size_t(p[2])*2+3)&~std::uint64_t(3);
                rows.push_back({lo,static_cast<std::size_t>(end-lo)});if(p[9])writes.push_back(rows.back());}}

        auto reservation=memory_.reserve_edram_submission_coalesced(rows,writes,[&](auto at,auto bytes){device_->seed_edram_pages(at,bytes);},M::EdramSeedPolicy::ReuseDirty);
        device_->run_physical_color(p,vertices,offset,stride,zoffset,zstride,texture,[&]{reservation.begin_submission();});
        return true;
    }
};
}
