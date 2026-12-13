#pragma once
#include "psp_nativemaker/scheduler.hpp"
#include "psp_nativemaker/mpeg_demux.hpp"
#include "psp_nativemaker/video.hpp"
#include "psp_nativemaker/atrac.hpp"
#include <deque>
#include <map>
#include <span>
namespace psp_nativemaker {
struct PsmfStream {std::uint8_t id{},subid{};std::uint32_t width{},height{};};
struct PsmfHeader {std::uint32_t offset{},size{};std::uint64_t first_pts{},last_pts{};std::vector<PsmfStream> streams;};
std::optional<PsmfHeader> parse_psmf_header(std::span<const std::uint8_t>);
// Bounded MPEG transport and complete-clip AVC subset.
class Mpeg : public std::enable_shared_from_this<Mpeg> {
public:
    Mpeg(psprecomp::Runtime&r,std::shared_ptr<Scheduler>s,VideoDecoder d={},AtracDecoder audio={},VideoStreamDecoder stream={}):rt_(r),scheduler_(std::move(s)),decoder_(std::move(d)),audio_decoder_(std::move(audio)),stream_decoder_(std::move(stream)){}
    void install_imports();
    // Explicit module leases bind load/start/stop/unload to the actual host
    // media service; absence of a lease preserves ordinary preloaded HLE use.
    enum class FirmwareRole:unsigned {VideoCodec,MpegBase,MpegLibrary};
    bool acquire_firmware(FirmwareRole);
    bool start_firmware(FirmwareRole);
    bool stop_firmware(FirmwareRole);
    bool release_firmware(FirmwareRole);
    std::optional<std::vector<std::uint8_t>> consume_packets(std::uint32_t ring,std::uint32_t count);
    std::optional<std::vector<PesPayload>> demux_packets(std::uint32_t ring,std::uint32_t count);
private:
    using Packet=std::array<std::uint8_t,2048>;
    struct Ring {std::uint32_t address{},data{},capacity{},callback{},common{},gp{},write{},read{},context{};bool busy{};std::deque<Packet> queue;MpegDemux demux;};
    struct AccessUnit {std::size_t offset{},size{};std::uint64_t pts{~0ull},dts{~0ull};};
    struct Mark {std::size_t offset{};std::uint64_t pts{~0ull},dts{~0ull};};
    struct PacketUse {std::size_t video_end{},audio_end{};};
    struct AuSlot {std::uint32_t es{};bool pending{},audio{};};
    struct Context {
        std::uint32_t handle{},ring{},width{},stream{},channel{},audio_stream{},audio_channel{};
        std::optional<PsmfHeader> header;
        std::array<bool,2> es{};
        std::map<std::uint32_t,AuSlot> aus;
        std::vector<std::uint8_t> video;
        std::vector<Mark> marks;
        std::vector<AccessUnit> units;
        std::vector<VideoFrame> frames;
        std::unique_ptr<VideoFrameReader> frame_reader;
        std::optional<VideoFrame> frame_pending;
        std::vector<std::uint8_t> audio;
        std::vector<Mark> audio_marks;
        std::vector<AccessUnit> audio_units;
        std::vector<std::int16_t> pcm;
        std::size_t bytes{},cursor{},audio_cursor{},video_consumed{},audio_consumed{};
        // Terminal batch remains resident until its selected payload is consumed.
        std::deque<PacketUse> retained;
        bool video_stopped{};
        bool prepared{},fault{},transport_fault{},audio_prepared{},audio_fault{};
        std::uint32_t pending_au{},pending_audio{};
    };
    psprecomp::Runtime&rt_;std::shared_ptr<Scheduler> scheduler_;bool initialized_{};VideoDecoder decoder_;AtracDecoder audio_decoder_;VideoStreamDecoder stream_decoder_;std::uint32_t next_stream_{1};
    enum class Lease:unsigned {Unclaimed,Loaded,Started};
    std::array<Lease,3> firmware_{};
    bool firmware_ready()const;
    std::map<std::uint32_t,Ring> rings_;std::map<std::uint32_t,Context> contexts_;
    Ring* ring(std::uint32_t);Context* context(std::uint32_t);
    void sync(Ring&);
    std::uint32_t construct(std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
    std::uint32_t create(std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
    std::uint32_t put(std::uint32_t,std::uint32_t,std::uint32_t);
    std::uint32_t header(std::uint32_t,std::uint32_t,bool);
    void retire_packets(Context&);
    void reset_video(Context&);
    void reset_audio(Context&);
    void reset_clip(Context&);
    std::uint32_t drain_clip(Context&);
    std::uint32_t prepare_audio(Context&);
    std::uint32_t get_atrac(Context&,std::uint32_t,std::uint32_t,std::uint32_t);
    std::uint32_t decode_atrac(Context&,std::uint32_t,std::uint32_t,std::uint32_t);
    std::uint32_t prepare_video(Context&);
    std::uint32_t get_avc(Context&,std::uint32_t,std::uint32_t,std::uint32_t);
    std::uint32_t decode_avc(Context&,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
    bool protected_range(std::uint32_t,std::uint32_t,bool aus=true) const;
};
std::shared_ptr<Mpeg> install_mpeg(psprecomp::Runtime&,std::shared_ptr<Scheduler>,VideoDecoder decoder={},AtracDecoder audio_decoder={},VideoStreamDecoder stream_decoder={});
}
