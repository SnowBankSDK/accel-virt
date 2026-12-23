#ifndef AV_RENDERER_CONTEXT_PLANE_HPP
#define AV_RENDERER_CONTEXT_PLANE_HPP

#include "core/support/growable_array.hpp"
#include "core/support/object_storage.hpp"
#include "device/context/context_label.hpp"
#include "device/context/context_plane.hpp"
#include "device/context/context_reply.hpp"
#include "device/isolation/late_answers.hpp"
#include "device/isolation/remote_copy.hpp"
#include "device/isolation/remote_context.hpp"
#include "proto/context/context_capacity.hpp"
#include "device/isolation/renderer_link.hpp"
#include "device/memory/blob_table.hpp"
#include "device/present/present_frames.hpp"
#include "proto/context/device_uuid.hpp"
#include "proto/renderer/exported_image_message.hpp"
#include "proto/renderer/guest_blob_message.hpp"
#include "proto/renderer/hello_message.hpp"
#include "proto/renderer/ready_message.hpp"
#include "proto/renderer/renderer_extent.hpp"
#include "proto/virtio_gpu/gpu_response.hpp"

#include <stdint.h>

namespace av {

class SurfacePair;
class SurfacePoint;
class HostBlobErrand;

class FenceInterrupts;
class Host;
class RendererAnswer;
struct RendererContextPlaneProbe;

class RendererContextPlane final : public ContextPlane, private LateAnswers {
public:
    static constexpr uint32_t max_contexts = context_capacity::contexts;
    static constexpr uint32_t max_path = HelloMessage::max_path_length;
    static constexpr uint32_t max_losses = 3u;
    static constexpr uint64_t loss_window_ns = 60000000000u;
    static constexpr uint32_t max_heads = 16u;
    static constexpr uint64_t answer_patience_ns = uint64_t{GpuResponse::patience_ms} * 1000000u;
    static constexpr uint64_t greeting_patience_ns = uint64_t{RendererLink::hello_timeout_ms} * 1000000u;
    static constexpr uint64_t request_patience_ns = uint64_t{RendererLink::request_timeout_ms} * 1000000u;
    // The renderer starts a copy within one limit or skips it, and waits for the GPU for one more; the third covers
    // what those two leave out.
    static constexpr uint64_t copy_patience_ns = 3u * uint64_t{PresentFrames::copy_wait_ms} * 1000000u;
    // A present sends its copy once the wait for the one before ran out: at 0, 1, 2 and 3 waits.
    static constexpr uint32_t max_sent_copies = 4u;
    static constexpr uint64_t unwatched = UINT64_MAX;

    RendererContextPlane(Host &host, BlobTable &blobs, FenceInterrupts &interrupts);
    ~RendererContextPlane();

    [[nodiscard]] Status configure(const char *renderer, const char *executor);

    [[nodiscard]] Status accept(const AvExecutorOps *executor) override;
    [[nodiscard]] Status initialize() override;
    [[nodiscard]] Status start(const uint8_t *gpu_uuid, const CapsetInfo &capset) override;
    void                 stop() override;
    uint32_t             sub_apis() const override;
    [[nodiscard]] Status allocate_memory(uint32_t context, uint64_t key, uint64_t size, uint32_t request,
                                         AvHostMemory &memory) override;
    void                 free_memory(uint64_t key) override;
    [[nodiscard]] Status hand_memory(HostBlobErrand &errand, ServiceThread &service) override;
    [[nodiscard]] Status hand_off(Errand &errand, ServiceThread &service) override;
    [[nodiscard]] Status alias_memory(uint64_t key, const ContextPlane &lender, uint64_t lender_key,
                                      AvHostMemory &memory) override;
    uint32_t             memory_domain() const override;
    bool                 shares_memory() const override;

    [[nodiscard]] Status create(uint32_t id, const char *name, ContextReply &reply) override;
    [[nodiscard]] Status destroy(uint32_t id) override;
    void                 destroy_all() override;
    bool                 holds(uint32_t id) override;
    [[nodiscard]] Status bind(uint32_t id, const ContextSetup &setup, const CapsetInfo &capset,
                              ContextReply &reply) override;
    bool                 holds_doorbell(uint32_t index) override;
    bool                 retiring_pins(uint32_t resource) override;
    bool                 awaits_retiring_writer(uint32_t resource) override;
    uint32_t             live() const override;
    uint32_t             reaping() const override;

    void blob_created(uint32_t id) override;
    void blob_released(uint32_t id) override;
    void shared_released(const uint8_t *gpu_uuid, uint64_t object_id) override;
    void interrupts_changed(bool connected) override;
    void renderer_lost() override;

    bool export_image(const uint8_t *gpu_uuid, uint64_t key, AvExportedImage &image) override;
    bool exports_off_main_loop() const override;
    bool post_export(const uint8_t *gpu_uuid, uint32_t head, uint64_t key) override;
    bool exporting(uint32_t head) const override;
    void take_answers() override;
    bool composes() const override;
    bool compose_planes(const uint8_t *gpu_uuid, const AvScanoutPlane *planes, uint32_t count, uint32_t width,
                        uint32_t height, AvExportedImage &image) override;
    bool read_image(const uint8_t *gpu_uuid, uint64_t key, void *pixels, uint32_t stride, uint32_t width,
                    uint32_t height) override;
    bool reads_frames() const override;
    bool map_frame(const uint8_t *gpu_uuid, const SurfacePoint &frame, uint32_t wait_ms, AvFrameView &view) override;
    void unmap_frame(const uint8_t *gpu_uuid, const SurfacePoint &frame) override;
    bool copies_surfaces() const override;
    bool reads_surfaces() const override;
    bool copy_surface(const uint8_t *gpu_uuid, const SurfacePair &surfaces, const AvCopyRegion *regions,
                      uint32_t count, uint32_t wait_ms) override;
    bool map_surface(const uint8_t *gpu_uuid, uint64_t surface, uint32_t wait_ms, AvFrameView &view) override;
    void unmap_surface(const uint8_t *gpu_uuid, uint64_t surface) override;
    bool exports_surfaces() const override;
    bool export_surface(const uint8_t *gpu_uuid, uint64_t surface, uint32_t flags, AvExportedImage &image) override;
    bool sync_surface(const uint8_t *gpu_uuid, uint64_t surface, uint32_t flags, uint64_t &writes, int &fd) override;

    void send_copy();
    void refuse_copies();
    void abandon_copies();

    bool alive() const;
    uint32_t epoch() const;

    void report(StateWriter &writer) override;
    bool invariants_hold() const override;

private:
    [[nodiscard]] Status launch();
    void                 relaunch();
    uint32_t             next_hello();
    [[nodiscard]] Status introduce();
    [[nodiscard]] Status send_regions();
    [[nodiscard]] Status mirror(uint32_t id);
    [[nodiscard]] Status mirror_guest(uint32_t id, const BlobWindow &pages);
    [[nodiscard]] Status send_interrupt_lines();
    void                 give_up();
    bool                 may_restart();
    void                 drop_images();
    [[nodiscard]] Status send_export(uint32_t head, uint64_t key);
    [[nodiscard]] Status take(const RendererAnswer &answer) override;
    [[nodiscard]] Status take_export(const RendererAnswer &answer);
    [[nodiscard]] Status take_memory(const RendererAnswer &answer);
    [[nodiscard]] Status take_ready(const RendererAnswer &answer);
    [[nodiscard]] Status take_reply(const RendererAnswer &answer);
    void                 take_created(uint32_t index, Status outcome);
    [[nodiscard]] Status room_to_ask();
    [[nodiscard]] Status occupy_slot(uint32_t id, const char *name);
    [[nodiscard]] Status hold_create(uint32_t id, const char *name, ContextReply &reply);
    bool                 holds_create(uint32_t id) const;
    void                 create_held();
    void                 fail_held_creates();
    void                 fail_asked_creates();
    void                 forsake_asked_creates();
    void                 fail_asked_memory();
    bool                 adopt_export(const ExportedImageMessage &exported, int received, AvExportedImage &image);
    uint64_t             earliest_deadline() const;
    void                 watch();
    ObjectStorage<RemoteContext> *slot_of(uint32_t id);

    class PostedExport {
    public:
        PostedExport();

        bool post(uint64_t key);
        void sent(uint64_t sequence, uint64_t deadline);
        bool awaits(uint64_t sequence) const;
        bool answered();
        bool next(uint64_t &key);
        void reset();
        void earlier(uint64_t &deadline) const;
        bool idle() const;

    private:
        bool     sent_;
        bool     stale_;
        bool     queued_;
        uint64_t sequence_;
        uint64_t deadline_;
        uint64_t queued_key_;

        friend struct RendererContextPlaneProbe;
    };
    class HeldCreate {
    public:
        HeldCreate(uint32_t id, const char *name, const ContextReply &reply);

        uint32_t    id() const;
        const char *name() const;
        bool        wanted() const;
        void        conclude(Status status);
        void        asked(uint64_t sequence, uint64_t deadline);
        bool        awaits(uint64_t sequence) const;
        void        earlier(uint64_t &deadline) const;

    private:
        uint32_t     id_;
        ContextLabel label_;
        ContextReply reply_;
        uint64_t     sequence_;
        uint64_t     deadline_;
    };
    void ask_create(HeldCreate held);
    class AskedMemory {
    public:
        AskedMemory(HostBlobErrand &errand, uint64_t sequence, uint64_t deadline);

        bool awaits(uint64_t sequence) const;
        void answer(Status status, const AvHostMemory &memory) const;
        void earlier(uint64_t &deadline) const;

    private:
        HostBlobErrand *errand_;
        uint64_t        sequence_;
        uint64_t        deadline_;
    };
    struct SentCopy {
        uint64_t sequence_;
        uint64_t deadline_;
    };
    void               watch_copy(uint64_t sequence);
    [[nodiscard]] bool end_copy(uint64_t sequence);
    void               forget_copies();

    Host            &host_;
    BlobTable       &blobs_;
    FenceInterrupts &interrupts_;
    RendererLink     link_;
    RemoteCopy       copy_;
    char             renderer_[max_path + 2u];
    char             executor_[max_path + 2u];
    uint32_t         executor_length_;
    DeviceUuid       gpu_uuid_;
    uint8_t          capset_[HelloMessage::max_capset_length];
    uint32_t         capset_length_;
    ReadyMessage     ready_;
    bool             configured_;
    bool             alive_;
    bool             interrupts_on_;
    bool             taking_;
    bool             draining_;
    bool             doomed_;
    uint64_t         wake_at_;
    uint32_t         epoch_;
    uint64_t         greeting_;
    uint64_t         greeting_deadline_;
    SentCopy         sent_copies_[max_sent_copies];
    uint64_t         losses_[max_losses];
    uint32_t         loss_count_;
    int              images_[ExportedImageMessage::slots];
    PostedExport     posted_[max_heads];
    GrowableArray<AskedMemory> asked_;
    GrowableArray<HeldCreate> held_creates_;
    GrowableArray<HeldCreate> asked_creates_;
    GrowableArray<uint32_t> mirrored_;
    ObjectStorage<RemoteContext> slots_[max_contexts];
    RendererExtent   extents_[GuestBlobMessage::max_extents];
    uint8_t          body_[RendererMessageHeader::max_body_length];

    friend struct RendererContextPlaneProbe;
};

}

#endif
