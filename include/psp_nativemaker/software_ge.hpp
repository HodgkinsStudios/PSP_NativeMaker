#pragma once
#include "psp_nativemaker/ge.hpp"
#include "psp_nativemaker/gl_compute_raster.hpp"
#include "psp_nativemaker/gl_edram_draw_session.hpp"
#include "psp_nativemaker/canonical_cost.hpp"
namespace psp_nativemaker {
class RasterRowPool;
// Reference raster path: explicit supported subset; writes actual guest VRAM.
class SoftwareGe final:public GeBackend {
public:
    // Diagnostic oracle: false retains the full polygon clip path.
    explicit SoftwareGe(bool fast_inside_triangles=true, bool cache_inside_projection=true, bool draw_scratch=true, bool direct_edram=true, bool direct_texture=true, bool early_depth=false, bool fast_geometry=true, bool fast_raster=true) noexcept;
    // Explicit opt-in; the default threshold avoids tiny GPU submissions.
    void enable_gl_compute(std::uint64_t minimum_work=16384,bool batching=false,bool resident=false,bool multistate=false,bool hardware=false,bool canonical=false,bool canonical_adaptive=false,bool canonical_ram_clut=false);
    bool wants_batching()const noexcept override{return gl_batch_enabled_||gl_canonical_enabled_;}
    bool defer_validated_ram_clut()noexcept override;
    void begin_batch()override;
    void flush_batch()override;
    void flush_batch(GeFlushReason)override;
    void end_batch(GeFlushReason)override;
    void end_batch()override;
    struct BatchStats {std::uint64_t queued{},gpu_groups{},gpu_logical_draws{},cpu_groups{},cpu_logical_draws{},max_group{},empty_barriers_avoided{};};
    BatchStats batch_stats()const noexcept{return batch_stats_;}
    // Bounding-box candidate work, not covered pixels. Zero-work draws are
    // accounted separately from nonempty draws below the GPU threshold.
    struct DrawWorkStats {std::array<std::array<std::uint64_t,8>,7> calls{},candidate_pixels{};std::array<std::uint64_t,32> nonempty_state{};std::uint64_t first_plane_rejections{};};
    DrawWorkStats draw_work_stats()const noexcept{return draw_work_stats_;}
    // Exact-byte validated decoded-texture cache; no guest memory hooks needed.
    void enable_texture_cache() noexcept{texture_cache_enabled_=true;}
    struct TextureCacheStats {std::uint64_t hits{},misses{},bypasses{},decoded_texels{},batch_retained{},batch_adopted{},palette_hits{},palette_misses{};};
    TextureCacheStats texture_cache_stats()const noexcept{return texture_cache_stats_;}
    struct RowWorkerStats {std::uint64_t textured_dispatches{},textured_jobs{},textured_candidates{},pooled_dispatches{},pool_threads_started{};};
    RowWorkerStats row_worker_stats()const noexcept{return row_worker_stats_;}
    struct CanonicalStats {std::uint64_t accepted{},logical_draws{},declined{},attachment_declined{},sessions{},barriers{},prepare_declined{},layout_declined{},fallback_barriers{},event_barriers{},immediate_barriers{},fault_barriers{},fallback_runs{},fallback_groups{},cost_declined{},access_pages{},write_pages{},read_only_pages{},dirty_reused_pages{},cold_candidates{},cold_physical_bytes{},cold_compact_bytes{},ram_clut_skips{},ram_clut_pending_skips{},cold_queued_candidates{},cold_queued_declined{};std::array<std::uint64_t,7> access_histogram{};std::array<std::uint64_t,static_cast<unsigned>(GeFlushReason::Count)> flush_reasons{};};
    CanonicalStats canonical_stats()const noexcept{return canonical_stats_;}
    GlComputeRaster::PageStoreStats canonical_page_stats()const noexcept{return gl_?gl_->page_store_stats():GlComputeRaster::PageStoreStats{};}
    ~SoftwareGe() override;
    GlComputeRaster::Stats gl_stats() const noexcept{return gl_?gl_->stats():GlComputeRaster::Stats{};}
    void draw(psprecomp::GuestMemory &,GeRegisters &,unsigned primitive,unsigned count) override;
    void draw_immediate(psprecomp::GuestMemory &,const GeRegisters &,unsigned primitive,std::uint32_t flags,std::span<const GeImmediateVertex>) override;
private:
    bool fast_inside_triangles_;
    bool cache_inside_projection_;
    bool draw_scratch_;
    bool direct_edram_;
    bool direct_texture_;
    bool early_depth_;
    bool fast_geometry_;
    bool fast_raster_;
    std::shared_ptr<GlComputeRaster> gl_;
    std::unique_ptr<GlEdramDrawSession> canonical_session_;
    bool gl_canonical_enabled_=false,gl_canonical_adaptive_=false,gl_canonical_ram_clut_=false;
    void record_canonical(const CanonicalFootprint&,std::uint64_t uploads);
    CanonicalStats canonical_stats_{};
    enum class CanonicalBarrier { Fallback, Event, Immediate, Fault };
    void close_canonical(CanonicalBarrier reason);
    bool ensure_canonical(psprecomp::GuestMemory&);
    struct BatchState;
    std::unique_ptr<BatchState> batch_;
    std::vector<std::unique_ptr<BatchState>> groups_;
    bool gl_batch_enabled_=false,batch_active_=false,gl_resident_enabled_=false,gl_multistate_enabled_=false;
    void split_group();
    void flush_legacy_groups(std::span<std::unique_ptr<BatchState>> pending);
    BatchStats batch_stats_{};
    DrawWorkStats draw_work_stats_{};
    std::uint64_t gl_minimum_work_=16384;
    struct CachedTexture {std::vector<std::uint32_t> key;std::shared_ptr<const std::vector<std::uint32_t>> pixels;std::vector<std::uint8_t> bytes;std::uint64_t stamp{};};
    std::array<CachedTexture,16> texture_cache_{};
    // A CLUT is a register snapshot, not a guest-memory pointer. Keep a
    // single exact-byte validated immutable decoded snapshot for indexed draws.
    std::array<std::uint8_t,1024> palette_cache_bytes_{};
    std::uint32_t palette_cache_config_{};
    std::size_t palette_cache_loaded_{};
    std::shared_ptr<const std::vector<std::array<unsigned,4>>> palette_cache_;
    bool texture_cache_enabled_=false;
    TextureCacheStats texture_cache_stats_{};
    RowWorkerStats row_worker_stats_{};
    std::unique_ptr<RasterRowPool> row_pool_;
    std::uint64_t texture_cache_stamp_=0;
    std::array<double,3> normal_carry_{};
    void draw_impl(psprecomp::GuestMemory &,GeRegisters &,unsigned,unsigned,std::span<const GeImmediateVertex>);
};
std::shared_ptr<SoftwareGe> install_software_ge(const std::shared_ptr<Ge>&,bool early_depth=false,bool gl_compute=false,bool texture_cache=false,bool gl_batch=false,bool gl_resident=false,bool gl_multistate=false,bool gl_hardware=false,bool gl_canonical=false,bool gl_canonical_adaptive=false,bool gl_canonical_ram_clut=false);
}
