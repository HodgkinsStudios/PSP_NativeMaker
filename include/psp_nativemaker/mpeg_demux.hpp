#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <vector>
namespace psp_nativemaker {
struct PesPayload {
    std::uint8_t stream{};
    std::optional<std::uint8_t> private_substream;
    std::optional<std::uint64_t> pts,dts;
    std::vector<std::uint8_t> data; // private stream retains full payload including substream ID
    std::uint64_t stream_offset{}; // absolute offset of data in input since reset
};
// Incremental MPEG-2 program-stream parser; bounded PES lengths only.
// A malformed stream faults until reset. No access-unit or codec assumptions.
class MpegDemux {
public:
    std::optional<std::vector<PesPayload>> push(std::span<const std::uint8_t> bytes);
    bool complete()const noexcept{return !fault_&&pending_.empty();}
    bool faulted()const noexcept{return fault_;}
    void reset(){pending_.clear();offset_=0;fault_=ended_=false;}
private:
    std::vector<std::uint8_t> pending_;
    std::uint64_t offset_{};
    bool fault_{},ended_{};
};
}
