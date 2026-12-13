#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <stdexcept>
#include <cstddef>
#include <functional>
namespace psp_nativemaker {
class GlEdramDrawSession;
// Experimental synchronous OpenGL pixel oracle. GE validation, geometry,
// texture decoding and guest memory ownership remain in the shared renderer.
// No guest memory is committed until the complete dispatch/readback succeeds.
class GlUnavailable : public std::runtime_error {public:using std::runtime_error::runtime_error;};
class GlComputeRaster {
public:
    struct Stats {std::uint64_t draws{},fallbacks{},pixels{},upload_bytes{},download_bytes{},reused_bytes{},reuse_uploads{},tiled_draws{},tiled_pixels{},tile_candidate_tests{},rectangle_candidate_tests{};std::array<std::uint64_t,8> rejected{};std::uint64_t resident_reuses{},resident_commits{},resident_avoided_readback_bytes{},multistate_draws{},multistate_groups{},sprite_draws{},hardware_draws{},hardware_triangles{},hardware_fallbacks{},hardware_upload_bytes{},hardware_download_bytes{},hardware_transactions{},hardware_merged_groups{},hardware_target_reuse_bytes{},hardware_attachment_avoided_bytes{},hardware_attachment_upload_calls{},hardware_attachment_full_skips{},hardware_preflight_rejections{};std::uint64_t compute_upload_host_ns{},compute_dispatch_host_ns{},compute_readback_host_ns{},hardware_preflight_host_ns{},hardware_stage_host_ns{},hardware_attachment_host_ns{},hardware_draw_host_ns{},hardware_readback_host_ns{},hardware_publish_host_ns{};};
    GlComputeRaster();
    ~GlComputeRaster();
    GlComputeRaster(const GlComputeRaster&)=delete;
    GlComputeRaster& operator=(const GlComputeRaster&)=delete;
    const std::string& renderer() const noexcept;
    Stats stats() const noexcept;
    void fallback(unsigned reasons,std::uint64_t count=1) noexcept;
    // Parameters: x,y,width,height,triangle count,smooth,format,write mask,
    // depth test/write/function, texture width/height/clamp flags/filter/function/
    // alpha enable/double RGB/env color, alpha test/function/ref/mask,
    // color test/function/ref/mask. Blend, stencil, dither, logic and fog follow the color tests. Vertex stride: 14 doubles (xy z, u/w v/w
    // q/w, RGBA, secondary RGB, fog). Inputs/outputs packed guest pixels in uints.
    enum class TargetMode { Immediate, Begin, Reuse };
    // Deferred modes are restricted to a caller-owned identical slot mapping.
    // Caller must finish or abandon before any external target access.
    // Experimental vertex/fragment path. On rejection or GL failure the input
    // spans remain unchanged; caller can safely dispatch the reference path.
    void enable_hardware() noexcept;
    bool hardware_enabled() const noexcept;
    bool try_hardware(const std::array<std::uint32_t,80>&,std::span<const double>,
                      std::span<std::uint32_t>,std::span<std::uint32_t>,std::span<const std::uint32_t>);
    struct HardwareDraw {std::span<const std::uint32_t,80> state;std::span<const double> vertices;std::span<const std::uint32_t> texture;};
    // All draws use one union rectangle and one validated guest target. The
    // caller owns the canonical target identity and external event barriers.
    bool try_hardware_batch(std::span<const HardwareDraw>,std::span<std::uint32_t>,std::span<std::uint32_t>,const std::function<void()>& stage={});
    // Experimental canonical physical EDRAM storage, separate from raster slots.
    // Caller must reserve/arm all source and destination pages with GuestMemory,
    // use this same owner for all dirty reuse, and detach before destroying it.
    // Device errors poison the store; readback must throw rather than return stale data.
    struct PageStoreStats {std::uint64_t uploads{},readbacks{},copies{},copied_bytes{},upload_calls{},readback_calls{};};
    void seed_edram_page(std::uint32_t offset,std::span<const std::uint8_t> bytes);
    void seed_edram_pages(std::uint32_t offset,std::span<const std::uint8_t> bytes);
    void read_edram_pages(std::uint32_t offset,std::span<std::uint8_t> bytes);
    void read_edram_page(std::uint32_t offset,std::span<std::uint8_t> bytes);
    void copy_edram_device(std::uint32_t source,std::uint32_t destination,std::size_t length);
    PageStoreStats page_store_stats() const noexcept;
    void finish(std::span<std::uint32_t>,std::span<std::uint32_t>);
    void abandon() noexcept;
    void run(const std::array<std::uint32_t,80>&,std::span<const double>,
             std::span<std::uint32_t>,std::span<std::uint32_t>,std::span<const std::uint32_t>,
             std::span<const std::uint32_t> tiles={},TargetMode mode=TargetMode::Immediate,
             std::span<const std::uint32_t> states={});
private:
    friend class GlEdramDrawSession;
    // The callback retains this token if a failed close leaves dirty pages.
    // A shared GL context cannot be assigned to a second memory owner then.
    std::weak_ptr<const int> physical_owner_token_;
    void run_physical_color(const std::array<std::uint32_t,80>&,std::span<const double>,
                            std::uint32_t offset,std::uint32_t stride,
                            std::uint32_t depth_offset,std::uint32_t depth_stride,
                            std::span<const std::uint32_t> texture,
                            const std::function<void()>& arm);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
