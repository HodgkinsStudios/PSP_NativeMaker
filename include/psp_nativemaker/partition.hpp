#pragma once
#include "psprecomp/runtime.hpp"
#include <map>
#include <memory>
#include <optional>
namespace psp_nativemaker {
// User partition service, with explicit loader-owned bounds. End is exclusive.
// Host implementation phase 1; PSP error values/edge cases need hardware validation.
struct Block { std::uint32_t address, size; };
enum class BlockOwner { User, ThreadStack, FixedPool };
enum class Allocation : std::uint32_t { Low=0, High=1, Fixed=2, LowAligned=3, HighAligned=4 };
class Partition {
public:
    Partition(std::uint32_t begin, std::uint32_t end,
        std::shared_ptr<psprecomp::UidSource> uids=std::make_shared<psprecomp::UidSource>());
    std::optional<std::uint32_t> allocate(std::uint32_t size, Allocation mode, std::uint32_t argument=0, BlockOwner owner=BlockOwner::User);
    bool release(std::uint32_t uid,BlockOwner owner=BlockOwner::User);
    std::optional<Block> block(std::uint32_t uid,BlockOwner owner=BlockOwner::User) const;
    Block bounds() const noexcept {return bounds_;}
    bool uses(const std::shared_ptr<psprecomp::UidSource>& uids) const noexcept {return uids_==uids;}
    std::uint32_t max_free() const;
    std::uint32_t total_free() const;
private:
    std::map<std::uint32_t,std::uint32_t> free_; // address -> size
    struct Record {Block block;BlockOwner owner;};
    std::map<std::uint32_t,Record> used_;
    Block bounds_;
    std::shared_ptr<psprecomp::UidSource> uids_;
};
// Owns service state through Runtime's HLE callbacks. Install once before dispatch.
// The loader must exclude all executable segments, externally reserved regions. Scheduler-owned stacks may share this partition.
std::shared_ptr<Partition> install_user_partition(psprecomp::Runtime &runtime,
    std::uint32_t begin, std::uint32_t end);
}
