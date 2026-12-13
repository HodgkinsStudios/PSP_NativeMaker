#pragma once
#include "psprecomp/runtime.hpp"
#include <functional>
#include <memory>
#include <span>
namespace psp_nativemaker {
struct VideoFrame {std::uint32_t width{},height{};std::vector<std::uint8_t> rgba;};
using VideoDecoder=std::function<std::optional<std::vector<VideoFrame>>(std::span<const std::uint8_t>,std::uint32_t,std::uint32_t,std::uint32_t)>;
// Optional pull decoder: complete compressed transport, one decoded frame
// at a time. finish() must verify EOF/exit status and exact expected count.
class VideoFrameReader {
public:
    virtual ~VideoFrameReader()=default;
    virtual std::optional<VideoFrame> next()=0;
    virtual bool finish()=0;
};
using VideoStreamDecoder=std::function<std::unique_ptr<VideoFrameReader>(std::span<const std::uint8_t>,std::uint32_t,std::uint32_t,std::uint32_t)>;
#ifdef PSP_NATIVEMAKER_POSIX_IO
VideoDecoder ffmpeg_avc_decoder(std::string trusted_absolute_executable);
VideoStreamDecoder ffmpeg_avc_stream_decoder(std::string trusted_absolute_executable);
#endif
// Complete bounded PSMF clip decode host API. Not the guest sceMpeg AVC ABI.
std::optional<std::vector<VideoFrame>> decode_psmf_clip(std::span<const std::uint8_t>,const VideoDecoder&,std::uint32_t max_frames=600);
bool write_video_frame(psprecomp::GuestMemory&,const VideoFrame&,std::uint32_t address,std::uint32_t stride,std::uint32_t format);
}
