#include "psp_nativemaker/partition.hpp"
#include <algorithm>
#include <bit>
#include <stdexcept>
namespace psp_nativemaker {
namespace {
constexpr std::uint32_t granule=256;
constexpr std::uint32_t alloc_error=0x80020190u, unknown_uid=0x800200CBu;
constexpr std::uint32_t bad_argument=0x80000107u;
std::uint64_t up(std::uint64_t n,std::uint64_t a) {return (n+a-1)&~(a-1);}
std::uint64_t down(std::uint64_t n,std::uint64_t a) {return n&~(a-1);}
}
Partition::Partition(std::uint32_t begin,std::uint32_t end, std::shared_ptr<psprecomp::UidSource> uids) : bounds_{begin,end-begin},uids_(std::move(uids)) {
    if (!uids_ || begin>=end || begin%granule || end%granule) throw std::invalid_argument("Invalid partition bounds");
    free_.emplace(begin,end-begin);
}
std::optional<std::uint32_t> Partition::allocate(std::uint32_t size,Allocation mode,std::uint32_t arg,BlockOwner owner) {
    if (!size || static_cast<std::uint32_t>(mode)>4) return {};
    const auto n=up(size,granule);
    std::uint64_t alignment=granule;
    if (mode==Allocation::LowAligned || mode==Allocation::HighAligned) {
        if (!std::has_single_bit(arg)) return {};
        alignment=std::max(arg,granule);
    }
    const bool high=mode==Allocation::High || mode==Allocation::HighAligned;
    auto fit=[&](auto it)->std::optional<std::uint64_t> {
        const std::uint64_t b=it->first,e=b+it->second;
        if (n>it->second) return {};
        const auto at=mode==Allocation::Fixed ? std::uint64_t(arg) : high ? down(e-n,alignment) : up(b,alignment);
        if (at<b || at+n>e || at%alignment) return {};
        return at;
    };
    auto chosen=free_.end(); std::optional<std::uint64_t> at;
    if (high) {for(auto it=free_.rbegin();it!=free_.rend();++it) if((at=fit(it))) {chosen=std::prev(it.base());break;}}
    else {for(auto it=free_.begin();it!=free_.end();++it) if((at=fit(it))) {chosen=it;break;}}
    if(!at) return {};
    const auto b=chosen->first; const std::uint64_t e=std::uint64_t(b)+chosen->second;
    const auto address=static_cast<std::uint32_t>(*at), length=static_cast<std::uint32_t>(n);
    const auto uid=uids_->allocate(); if(!uid) return {};
    free_.erase(chosen);
    if(*at>b) free_.emplace(b,address-b);
    if(*at+n<e) free_.emplace(address+length,static_cast<std::uint32_t>(e-*at-n));
    used_.emplace(uid,Record{{address,length},owner}); return uid;
}
bool Partition::release(std::uint32_t uid,BlockOwner owner) {
    auto it=used_.find(uid); if(it==used_.end()||it->second.owner!=owner) return false;
    auto [b,n]=it->second.block; used_.erase(it);
    auto right=free_.lower_bound(b);
    if(right!=free_.begin()) {auto left=std::prev(right); if(std::uint64_t(left->first)+left->second==b) {b=left->first;n+=left->second;free_.erase(left);}}
    if(right!=free_.end() && std::uint64_t(b)+n==right->first) {n+=right->second;free_.erase(right);}
    free_.emplace(b,n); return true;
}
std::optional<Block> Partition::block(std::uint32_t uid,BlockOwner owner) const {auto it=used_.find(uid);return it==used_.end()||it->second.owner!=owner?std::nullopt:std::optional<Block>(it->second.block);}
std::uint32_t Partition::max_free() const {std::uint32_t n=0;for(auto [a,s]:free_) n=std::max(n,s);return n;}
std::uint32_t Partition::total_free() const {std::uint32_t n=0;for(auto [a,s]:free_) n+=s;return n;}
std::shared_ptr<Partition> install_user_partition(psprecomp::Runtime &rt,std::uint32_t begin,std::uint32_t end) {
    constexpr auto base=psprecomp::GuestMemory::kPhysicalBase;
    if(begin<base+0x00800000u || end<=begin || std::uint64_t(end)>std::uint64_t(base)+rt.memory().size())
        throw std::invalid_argument("Partition must lie in canonical user RAM");
    auto state=std::make_shared<Partition>(begin,end,rt.uid_source());
    auto add=[&](std::uint32_t nid,auto handler){rt.register_hle("SysMemUserForUser",nid,handler);};
    add(0x237DBD4Fu,[state](psprecomp::Runtime &r,psprecomp::AllegrexContext &c){
        const auto type=c.gpr[6]; std::uint32_t arg=0;
        if(c.gpr[4]!=2 || type>4) {c.set_gpr(2,bad_argument);return;}
        if(type>=2) {auto a=r.guest_arg(c,4);if(!a){c.set_gpr(2,bad_argument);return;}arg=*a;}
        const auto uid=state->allocate(c.gpr[7],static_cast<Allocation>(type),arg);
        c.set_gpr(2,uid.value_or(alloc_error));
    });
    add(0x9D9A5BA1u,[state](auto &,auto &c){auto b=state->block(c.gpr[4]);c.set_gpr(2,b?b->address:0);});
    add(0xB6D61D02u,[state](auto &,auto &c){c.set_gpr(2,state->release(c.gpr[4])?0:unknown_uid);});
    add(0xA291F107u,[state](auto &,auto &c){c.set_gpr(2,state->max_free());});
    add(0xF919F628u,[state](auto &,auto &c){c.set_gpr(2,state->total_free());});
    // These firmware-specific SDK setters share one process-level value.
    // Store the guest-provided version exactly; the reference implementation
    // accepts unrecognized values as metadata too. Physical edge behavior and
    // version-dependent policy elsewhere in the kernel remain unverified.
    auto sdk=[state](auto &,auto &c){state->set_compiled_sdk_version(c.gpr[4]);c.set_gpr(2,0);};
    add(0x7591C7DBu,sdk); // original setter
    add(0x342061E5u,sdk); // 3.70
    add(0x315AD3A0u,sdk); // 3.80 / 3.90
    add(0xFC114573u,[state](auto &,auto &c){c.set_gpr(2,state->compiled_sdk_version().value_or(0));});
    add(0xF77D77CBu,[state](auto &,auto &c){state->set_compiler_version(c.gpr[4]);c.set_gpr(2,0);});
    return state;
}
}
