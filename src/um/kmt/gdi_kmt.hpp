#ifndef AV_GDI_KMT_HPP
#define AV_GDI_KMT_HPP

#include "core/support/status.hpp"
#include "guest/kmt/adapter_luids.hpp"
#include "guest/kmt/kmt.hpp"
#include "um/common/performance_clock.hpp"

#include <stdint.h>

struct _D3DKMT_CURRENTDISPLAYMODE;

namespace av {

class GdiKmt final : public Kmt {
public:
    static constexpr uint32_t wait_milliseconds = 10000u;

    GdiKmt();
    ~GdiKmt();
    GdiKmt(const GdiKmt &) = delete;
    GdiKmt &operator=(const GdiKmt &) = delete;

    [[nodiscard]] Status initialize();

    Status   enumerate_adapters(uint32_t *adapters, uint32_t capacity, uint32_t &count) override;
    Status   query_identity(uint32_t adapter, PciIdentity &identity) override;
    Status   query_driver_version(uint32_t adapter, uint32_t &version) override;
    Status   query_adapter_location(uint32_t adapter, PciLocation &location) override;
    Status   query_adapter_name(uint32_t adapter, uint16_t *name, uint32_t capacity) override;
    Status   query_umd_driver_version(uint32_t adapter, uint64_t &version) override;
    Status   query_segment_sizes(uint32_t adapter, uint64_t &dedicated_video, uint64_t &dedicated_system,
                                   uint64_t &shared_system) override;
    Status   query_native_gpu_fences(uint32_t adapter, bool &supported) override;
    Status   query_adapter_features(uint32_t adapter, UmdAdapterInfo &info) override;
    void     sleep_briefly() override;
    Status   close_adapter(uint32_t adapter) override;
    Status   adapter_luid(uint32_t adapter, uint64_t &luid) override;
    Status   primary_display_luid(uint64_t &luid) override;
    Status   query_video_memory(uint32_t adapter, MemorySegmentGroup group, uint64_t &budget,
                                uint64_t &usage) override;
    Status   create_device(uint32_t adapter, uint32_t &device) override;
    Status   destroy_device(uint32_t device) override;
    Status   create_allocation(uint32_t device, const uint8_t *descriptor, uint32_t size,
                               uint32_t &resource) override;
    Status   destroy_allocation(uint32_t device, uint32_t allocation) override;
    Status   create_shared_allocation(uint32_t device, uint8_t *private_data, uint32_t size,
                                      uint32_t &resource) override;
    Status   share_object(uint32_t device, uint32_t resource, uint64_t &handle) override;
    Status   destroy_shared_allocation(uint32_t device, uint32_t resource) override;
    Status   open_shared_object(uint32_t device, uint64_t handle, uint32_t &resource,
                                uint8_t *private_data, uint32_t capacity, uint32_t &written) override;
    Status   close_shared_object(uint64_t handle) override;
    Status   lock(uint32_t device, uint32_t allocation, void *&view) override;
    Status   unlock(uint32_t device, uint32_t allocation) override;
    Status   create_paging_queue(uint32_t device, uint32_t &queue, uint32_t &fence_object) override;
    Status   destroy_paging_queue(uint32_t queue) override;
    Status   make_resident(uint32_t queue, uint32_t allocation, uint64_t &paging_fence) override;
    Status   map_gpu_virtual_address(uint32_t queue, uint32_t allocation, uint64_t pages, uint64_t &address,
                                     uint64_t &paging_fence) override;
    Status   free_gpu_virtual_address(uint32_t adapter, uint64_t address, uint64_t pages) override;
    Status   wait_for_fence(uint32_t device, uint32_t fence_object, uint64_t fence) override;
    Status   create_context(uint32_t device, uint32_t &context) override;
    Status   create_hw_queue_context(uint32_t device, const uint8_t *private_data, uint32_t size,
                                     uint32_t &context) override;
    Status   create_context_virtual(uint32_t device, uint32_t node, const uint8_t *private_data, uint32_t size,
                                    uint32_t &context) override;
    Status   destroy_context(uint32_t context) override;
    Status   submit(uint32_t context, uint64_t commands, uint64_t length, const uint8_t *private_data,
                    uint32_t private_size) override;
    Status   wait_for_context(uint32_t device, uint32_t context) override;
    Status   create_hw_queue(uint32_t device, uint32_t context, GuestHwQueue &queue) override;
    Status   submit_to_hw_queue(uint32_t queue, uint64_t commands, uint64_t length, const uint8_t *private_data,
                                uint32_t private_size, uint64_t progress_fence_id) override;
    Status   wait_for_hw_queue(uint32_t device, uint32_t progress_fence, uint64_t value) override;
    Status   destroy_hw_queue(uint32_t queue) override;
    Status   create_doorbell(uint32_t queue, uint32_t ring, uint32_t &doorbell, void *&page,
                             const uint32_t *&status, uint64_t *&queued) override;
    Status   connect_doorbell(uint32_t doorbell) override;
    Status   destroy_doorbell(uint32_t doorbell) override;
    Status   notify_work_submission(uint32_t doorbell) override;
    Status   scanned_out_by(uint32_t adapter, uint32_t source, uint32_t &display, uint32_t &display_source) override;
    Status   wait_for_vertical_blank(uint32_t adapter, uint32_t device, uint32_t source) override;
    Status   scan_line(uint32_t adapter, uint32_t source, BeamPosition &position) override;
    Status   refresh_millihz(uint32_t adapter, uint32_t source, uint32_t &millihz) override;
    Status   escape(uint32_t adapter, uint32_t device, uint32_t context, uint8_t *data, uint32_t size) override;
    uint64_t performance_counter(uint64_t &frequency) const override;
    uint32_t last_code() const override;

private:
    [[nodiscard]] Status make_context(uint32_t device, const uint8_t *private_data, uint32_t size, uint32_t node,
                                      uint32_t &context);

    Status answer(int32_t code);
    Status await_event();
    [[nodiscard]] Status current_mode(uint32_t adapter, uint32_t source, _D3DKMT_CURRENTDISPLAYMODE &mode);
    void                 open_display();
    void                 close_display();
    [[nodiscard]] Status screen_luid(void *screen, uint64_t &luid);

    static constexpr uint32_t max_adapters = 16u;

    PerformanceClock clock_;
    void    *event_;
    uint32_t last_code_;
    AdapterLuids known_;
    uint32_t display_adapter_;
    uint32_t display_source_;
};

}

#endif
