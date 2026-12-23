#ifndef AV_RECORDING_CONTEXT_PLANE_HPP
#define AV_RECORDING_CONTEXT_PLANE_HPP

#include "device/context/context_plane.hpp"
#include "device/execution/executor_library.hpp"
#include "proto/resources/surface_pair.hpp"
#include "proto/resources/surface_point.hpp"

#include <atomic>
#include <cstdint>
#include <time.h>

namespace av {

class RecordingContextPlane final : public ContextPlane {
public:
    static constexpr std::uint32_t capacity = 64u;

    Status        accept(const AvExecutorOps *) override { return Status::ok; }
    Status        initialize() override { return Status::ok; }
    Status        start(const std::uint8_t *, const CapsetInfo &) override { return Status::ok; }
    void          stop() override {}
    std::uint32_t sub_apis() const override { return 0u; }
    Status        allocate_memory(std::uint32_t context, std::uint64_t key, std::uint64_t size,
                                  std::uint32_t request, AvHostMemory &memory) override;
    void          free_memory(std::uint64_t key) override;
    Status        hand_memory(HostBlobErrand &errand, ServiceThread &service) override;
    Status        hand_off(Errand &errand, ServiceThread &service) override;
    void          refuse_hand_off_at(std::uint32_t nth) { refuse_hand_off_ = nth; }
    std::uint32_t hand_offs() const { return hand_offs_; }
    Status        alias_memory(std::uint64_t key, const ContextPlane &lender, std::uint64_t lender_key,
                               AvHostMemory &memory) override
    {
        last_alias_ = AliasAsked{key, &lender, lender_key};
        aliases_++;
        if (!alias_) return Status::no_memory;
        memory = alias_memory_;
        return Status::ok;
    }
    std::uint32_t memory_domain() const override { return memory_domain_; }
    bool          shares_memory() const override { return true; }
    void          alias_as(const AvHostMemory &memory) { alias_ = true; alias_memory_ = memory; }
    void          set_memory_domain(std::uint32_t domain) { memory_domain_ = domain; }
    struct AliasAsked {
        std::uint64_t       key;
        const ContextPlane *lender;
        std::uint64_t       lender_key;
    };
    const AliasAsked &last_alias() const { return last_alias_; }
    std::uint32_t     aliases() const { return aliases_; }
    Status        create(std::uint32_t, const char *, ContextReply &) override { return Status::not_supported; }
    Status        destroy(std::uint32_t) override { return Status::not_found; }
    void          destroy_all() override {}
    bool          holds(std::uint32_t id) override { return id != 0u && id == held_context_; }
    void          hold_context(std::uint32_t id) { held_context_ = id; }
    Status        bind(std::uint32_t, const ContextSetup &, const CapsetInfo &, ContextReply &) override { return Status::not_supported; }
    bool          holds_doorbell(std::uint32_t) override { return false; }
    bool          retiring_pins(std::uint32_t) override { return false; }
    bool          awaits_retiring_writer(std::uint32_t) override { return false; }
    std::uint32_t live() const override { return 0u; }
    std::uint32_t reaping() const override { return 0u; }
    void          blob_created(std::uint32_t id) override { if (created_count_ < capacity) created_[created_count_++] = id; }
    void          blob_released(std::uint32_t id) override { if (released_count_ < capacity) released_[released_count_++] = id; }
    void          shared_released(const std::uint8_t *gpu_uuid, std::uint64_t object_id) override
    {
        shared_gpu_ = gpu_uuid;
        if (shared_count_ < capacity) shared_[shared_count_++] = object_id;
    }
    void          interrupts_changed(bool connected) override { connected_ = connected; changes_++; }
    void          renderer_lost() override { losses_++; }
    bool export_image(const std::uint8_t *, std::uint64_t, AvExportedImage &) override { return false; }
    bool exports_off_main_loop() const override { return false; }
    bool post_export(const std::uint8_t *, std::uint32_t, std::uint64_t) override { return false; }
    bool exporting(std::uint32_t) const override { return false; }
    void take_answers() override {}
    RecordingContextPlane() = default;
    RecordingContextPlane(const RecordingContextPlane &) = delete;
    RecordingContextPlane &operator=(const RecordingContextPlane &) = delete;
    ~RecordingContextPlane();

    bool composes() const override { return composes_; }
    bool compose_planes(const std::uint8_t *, const AvScanoutPlane *planes, std::uint32_t count, std::uint32_t width,
                        std::uint32_t height, AvExportedImage &image) override
    {
        composed_count_ = count;
        composed_width_ = width;
        composed_height_ = height;
        if (!composes_ || compose_refused_ || count == 0u || planes == nullptr) return false;
        if (composed_fd_ < 0 && composed_with_descriptor_) composed_fd_ = fresh_memfd();
        image = composed_image_;
        image.fd = composed_fd_;
        return true;
    }
    void          refuse_composition() { compose_refused_ = true; }
    void          compose_without_descriptor() { composed_with_descriptor_ = false; }
    void          report_exports_unavailable() { unavailable_ = true; }
    void          compose_as(const AvExportedImage &image) { composes_ = true; composed_image_ = image; }
    std::uint32_t composed_count() const { return composed_count_; }
    std::uint32_t composed_width() const { return composed_width_; }
    int           composed_fd() const { return composed_fd_; }
    bool read_image(const std::uint8_t *, std::uint64_t, void *, std::uint32_t, std::uint32_t, std::uint32_t) override
    { return false; }
    bool reads_frames() const override { return served_; }
    void stall_frames() { frames_stalled_ = true; }
    void release_frames() { frames_stalled_ = false; }
    bool frame_stalled() const { return frame_stalled_; }
    bool map_frame(const std::uint8_t *, const SurfacePoint &frame, std::uint32_t, AvFrameView &view) override
    {
        const timespec pause = {0, 100000};
        frame_stalled_ = frames_stalled_.load();
        while (frames_stalled_) nanosleep(&pause, nullptr);
        if (!frame.names() || !(frame == frame_) || snapshot_mapped_) return false;
        snapshot_mapped_ = true;
        view = snapshot_;
        return true;
    }
    void unmap_frame(const std::uint8_t *, const SurfacePoint &frame) override
    {
        if (frame == frame_) frame_ = SurfacePoint();
        snapshot_mapped_ = false;
        unmaps_++;
    }
    struct MemoryAsked {
        std::uint32_t context;
        std::uint64_t key;
        std::uint64_t size;
        std::uint32_t request;
    };
    MemoryAsked   last_memory() const { return last_memory_; }
    std::uint32_t memory_allocations() const { return memory_allocations_; }
    std::uint64_t freed(std::uint32_t index) const { return freed_[index]; }
    std::uint32_t freed_count() const { return freed_count_; }
    void          refuse_memory_at(std::uint32_t nth) { refuse_memory_ = nth; }
    void          answer_caching(std::uint32_t caching) { caching_ = caching; }
    void          answer_short() { short_ = true; }
    void          answer_long() { long_ = true; }
    void          answer_without_descriptor() { without_descriptor_ = true; }
    void          allocate_through(ExecutorLibrary &library) { library_ = &library; }
    void serve_frame(const SurfacePoint &frame, const AvFrameView &view)
    {
        frame_ = frame;
        snapshot_ = view;
        snapshot_mapped_ = false;
        served_ = true;
    }
    bool copies_surfaces() const override { return copies_; }
    bool copy_surface(const std::uint8_t *, const SurfacePair &surfaces, const AvCopyRegion *regions,
                      std::uint32_t count, std::uint32_t wait_ms) override
    {
        copies_asked_++;
        copied_ = surfaces;
        copied_regions_ = count;
        copy_wait_ms_ = wait_ms;
        copy_first_ = count != 0u && regions != nullptr ? regions[0] : AvCopyRegion{};
        return copies_ && !copy_refused_ && surfaces.names();
    }
    void          copy_through(bool refuse) { copies_ = true; copy_refused_ = refuse; }
    std::uint32_t copies_asked() const { return copies_asked_; }
    SurfacePair   copied() const { return copied_; }
    std::uint32_t copied_regions() const { return copied_regions_; }
    std::uint32_t copy_wait_ms() const { return copy_wait_ms_; }
    AvCopyRegion  copy_first() const { return copy_first_; }
    bool reads_surfaces() const override { return reads_surfaces_; }
    bool map_surface(const std::uint8_t *, std::uint64_t surface, std::uint32_t, AvFrameView &view) override
    {
        textures_asked_++;
        if (!reads_surfaces_ || surface == 0u || surface != texture_surface_ || texture_mapped_) return false;
        texture_mapped_ = true;
        view = texture_;
        return true;
    }
    void unmap_surface(const std::uint8_t *, std::uint64_t) override
    {
        texture_mapped_ = false;
        texture_unmaps_++;
    }
    void serve_texture(std::uint64_t surface, const AvFrameView &view)
    {
        texture_surface_ = surface;
        texture_ = view;
        reads_surfaces_ = true;
    }
    std::uint32_t textures_asked() const { return textures_asked_; }
    std::uint32_t texture_unmaps() const { return texture_unmaps_; }
    bool          texture_mapped() const { return texture_mapped_; }
    bool exports_surfaces() const override { return exports_; }
    bool export_surface(const std::uint8_t *gpu_uuid, std::uint64_t surface, std::uint32_t flags, AvExportedImage &image) override
    {
        export_gpu_ = gpu_uuid;
        export_flags_ = flags;
        exports_asked_++;
        if (!exported(surface)) {
            if (unavailable_) image.reserved = AV_EXPORT_UNAVAILABLE;
            return false;
        }
        image = exported_image_;
        image.fd = exported_fd_ ? fresh_memfd() : -1;
        return true;
    }
    bool sync_surface(const std::uint8_t *gpu_uuid, std::uint64_t surface, std::uint32_t flags, std::uint64_t &writes, int &fd) override
    {
        export_gpu_ = gpu_uuid;
        export_flags_ = flags;
        syncs_asked_++;
        if (!exported(surface)) return false;
        writes = writes_;
        fd = synced_fd_ ? fresh_eventfd() : -1;
        return true;
    }
    void export_as(std::uint64_t surface, const AvExportedImage &image, std::uint64_t writes,
                   std::uint64_t count = 1u)
    {
        exports_ = true;
        exported_surface_ = surface;
        exported_count_ = count;
        exported_image_ = image;
        writes_ = writes;
    }
    void export_without_descriptor() { exported_fd_ = false; }
    void sync_without_descriptor() { synced_fd_ = false; }
    std::uint32_t       exports_asked() const { return exports_asked_; }
    std::uint32_t       syncs_asked() const { return syncs_asked_; }
    const std::uint8_t *export_gpu() const { return export_gpu_; }
    std::uint32_t       export_flags() const { return export_flags_; }
    bool          snapshot_mapped() const { return snapshot_mapped_; }
    std::uint32_t unmaps() const { return unmaps_; }
    void report(StateWriter &) override {}
    bool invariants_hold() const override { return true; }

    std::uint32_t created(std::uint32_t index) const { return created_[index]; }
    std::uint32_t created_count() const { return created_count_; }
    std::uint32_t released(std::uint32_t index) const { return released_[index]; }
    std::uint32_t released_count() const { return released_count_; }
    std::uint64_t shared(std::uint32_t index) const { return shared_[index]; }
    std::uint32_t shared_count() const { return shared_count_; }
    const std::uint8_t *shared_gpu() const { return shared_gpu_; }
    bool          connected() const { return connected_; }
    std::uint32_t changes() const { return changes_; }
    std::uint32_t losses() const { return losses_; }

private:
    int fresh_memfd(std::uint64_t size = 4096u) const;
    int fresh_eventfd() const;

    bool exported(std::uint64_t surface) const
    {
        return exports_ && surface >= exported_surface_ && surface - exported_surface_ < exported_count_;
    }

    bool            composes_ = false;
    bool            compose_refused_ = false;
    bool            composed_with_descriptor_ = true;
    bool            unavailable_ = false;
    AvExportedImage composed_image_ = {};
    int             composed_fd_ = -1;
    std::uint32_t   composed_count_ = 0u;
    std::uint32_t   composed_width_ = 0u;
    std::uint32_t   composed_height_ = 0u;
    bool            exports_ = false;
    bool            exported_fd_ = true;
    bool            synced_fd_ = true;
    std::uint64_t   exported_surface_ = 0u;
    std::uint64_t   exported_count_ = 0u;
    AvExportedImage exported_image_ = {};
    std::uint64_t   writes_ = 0u;
    std::uint32_t   exports_asked_ = 0u;
    std::uint32_t   syncs_asked_ = 0u;
    const std::uint8_t *export_gpu_ = nullptr;
    std::uint32_t       export_flags_ = 0u;
    SurfacePoint    frame_;
    AvFrameView snapshot_ = {};
    bool            snapshot_mapped_ = false;
    MemoryAsked     last_memory_ = {};
    std::uint32_t   memory_allocations_ = 0u;
    std::uint32_t   refuse_hand_off_ = 0u;
    std::uint32_t   hand_offs_ = 0u;
    std::uint64_t   freed_[capacity] = {};
    std::uint32_t   freed_count_ = 0u;
    std::uint32_t   refuse_memory_ = 0u;
    bool            alias_ = false;
    AvHostMemory    alias_memory_ = {-1, 0u, 0u};
    AliasAsked      last_alias_ = {0u, nullptr, 0u};
    std::uint32_t   aliases_ = 0u;
    std::uint32_t   memory_domain_ = 1u;
    std::uint32_t   caching_ = AV_MEMORY_WRITE_BACK;
    bool            short_ = false;
    bool            long_ = false;
    bool            without_descriptor_ = false;
    ExecutorLibrary *library_ = nullptr;
    std::uint32_t   held_context_ = 0u;
    bool            served_ = false;
    bool            copies_ = false;
    bool            reads_surfaces_ = false;
    std::uint64_t   texture_surface_ = 0u;
    AvFrameView     texture_ = {};
    bool            texture_mapped_ = false;
    std::uint32_t   textures_asked_ = 0u;
    std::uint32_t   texture_unmaps_ = 0u;
    bool            copy_refused_ = false;
    std::uint32_t   copies_asked_ = 0u;
    SurfacePair     copied_;
    std::uint32_t   copied_regions_ = 0u;
    std::uint32_t   copy_wait_ms_ = 0u;
    AvCopyRegion    copy_first_ = {};
    std::uint32_t   unmaps_ = 0u;
    std::atomic<bool> frames_stalled_{false};
    std::atomic<bool> frame_stalled_{false};
    std::uint32_t created_[capacity] = {};
    std::uint32_t created_count_ = 0u;
    std::uint32_t released_[capacity] = {};
    std::uint32_t released_count_ = 0u;
    std::uint64_t shared_[capacity] = {};
    std::uint32_t shared_count_ = 0u;
    const std::uint8_t *shared_gpu_ = nullptr;
    bool          connected_ = false;
    std::uint32_t changes_ = 0u;
    std::uint32_t losses_ = 0u;
};

}

#endif
