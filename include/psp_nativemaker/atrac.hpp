#pragma once
#include "psprecomp/runtime.hpp"
#include <array>
#include <functional>
#include <optional>
#include <span>
#include <vector>
namespace psp_nativemaker {
struct AtracTrack {
    std::uint32_t bytes_per_frame{},samples_per_frame{},channels{},data_offset{},data_size{},file_size{},first_skip{},samples{};
    std::optional<std::array<std::uint32_t,2>> loop; // inclusive, logical samples
};
// Strict full-file RIFF subset. No guest-controlled filesystem or decoder path.
// Streaming prefixes are parsed internally only by the ATRAC service.
std::optional<AtracTrack> parse_atrac_wave(std::span<const std::uint8_t>);
// Host returns untrimmed 44.1 kHz stereo PCM for all compressed frames.
using AtracDecoder=std::function<std::optional<std::vector<std::int16_t>>(std::span<const std::uint8_t>,const AtracTrack&)>;
#ifdef PSP_NATIVEMAKER_POSIX_IO
AtracDecoder ffmpeg_atrac_decoder(std::string trusted_absolute_executable);
#endif
class Atrac {
public:
    Atrac(psprecomp::Runtime &r,AtracDecoder decoder):rt_(r),decoder_(std::move(decoder)){}
    void install_imports(const std::shared_ptr<Atrac>&);
private:
    struct Context {
        AtracTrack track;std::uint32_t guest_buffer{},cursor{};std::int32_t loops{};std::vector<std::int16_t> pcm;
        // A bounded host prefix cache retains compressed data already supplied by the guest.
        // The guest still observes a finite circular input buffer; no source is read implicitly.
        std::uint32_t stream_capacity{},stream_consumed{},decoded_bytes{};
        std::vector<std::uint8_t> compressed;
    };
    psprecomp::Runtime &rt_;AtracDecoder decoder_;std::array<std::optional<Context>,6> contexts_{};
    Context *find(std::uint32_t);
    std::uint32_t load(std::uint32_t,std::uint32_t,std::optional<std::uint32_t> replace={});
    std::uint32_t metadata(std::uint32_t,std::uint32_t,bool);
    std::uint32_t release(std::uint32_t);
    std::uint32_t add_stream(std::uint32_t,std::uint32_t);
    std::array<std::uint32_t,3> stream_info(const Context&) const;
    std::uint32_t remaining(const Context&) const;
    bool refresh_prefix(Context&);
    void consume_stream(Context&);
    std::uint32_t decode(std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
    std::uint32_t query(std::uint32_t,unsigned,std::uint32_t,std::uint32_t=0,std::uint32_t=0);
    std::uint32_t loops(std::uint32_t,std::uint32_t);
    std::uint32_t next(const Context&) const;
    bool pointer(std::uint32_t) const;
};
std::shared_ptr<Atrac> install_atrac(psprecomp::Runtime&,AtracDecoder decoder={});
}
