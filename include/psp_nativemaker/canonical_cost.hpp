#pragma once
#include "psprecomp/guest_memory.hpp"
#include <bitset>
#include <optional>
#include <utility>
namespace psp_nativemaker {
// Exact physical page union of an eligible rectangular target, not covered
// fragments. A profitability hint only: draw() still validates all state.
struct CanonicalFootprint {
    using M=psprecomp::GuestMemory;
    using Pages=std::bitset<M::kVramSize/M::kEdramPageSize>;
    Pages access,write;
    std::uint64_t transfer_bytes()const noexcept{return (access.count()+write.count())*M::kEdramPageSize;}
};
inline std::optional<CanonicalFootprint> canonical_footprint(std::uint32_t address,std::uint32_t stride,unsigned width,unsigned height,std::optional<std::pair<std::uint32_t,std::uint32_t>> depth,bool depth_write){
    using M=psprecomp::GuestMemory;
    if(!width||!height||width>1024||height>1024||(depth_write&&!depth))return {};
    CanonicalFootprint f;
    auto rows=[&](std::uint32_t a,std::uint32_t pitch,unsigned bytes,bool write){
        const auto c=M::canonical(a);if(c<M::kVramPhysicalBase||c-M::kVramPhysicalBase>=M::kVramAddressSpan||a%bytes||pitch%bytes||pitch<std::uint64_t(width)*bytes)return false;
        const auto off=(c-M::kVramPhysicalBase)&(M::kVramSize-1);const auto span=std::uint64_t(height-1)*pitch+std::uint64_t(width)*bytes;
        if(span>M::kVramSize-off)return false;
        for(unsigned y=0;y<height;++y){const auto lo=(std::uint64_t(off)+std::uint64_t(y)*pitch)&~std::uint64_t(3);const auto hi=(std::uint64_t(off)+std::uint64_t(y)*pitch+std::uint64_t(width)*bytes+3)&~std::uint64_t(3);
            for(auto i=lo/M::kEdramPageSize;i<(hi+M::kEdramPageSize-1)/M::kEdramPageSize;++i){f.access.set(i);if(write)f.write.set(i);}}
        return true;
    };
    if(!rows(address,stride,4,true))return {};
    if(depth&&!rows(depth->first,depth->second,2,depth_write))return {};
    return f;
}
// One cold owner session, no speculative reuse. Compare with the compact
// target upper bound; cached conventional uploads can be cheaper still.
inline bool canonical_cold_profitable(const CanonicalFootprint&f,std::uint64_t compact_bytes)noexcept{return f.transfer_bytes()<compact_bytes;}
}
