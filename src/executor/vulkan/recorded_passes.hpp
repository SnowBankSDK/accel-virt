#ifndef AV_RECORDED_PASSES_HPP
#define AV_RECORDED_PASSES_HPP

#include "core/support/growable_array.hpp"
#include "core/support/keyed_slots.hpp"
#include "core/support/object_pool.hpp"
#include "core/support/status.hpp"

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

class BlockSource;

// Each render pass's subpasses and their view masks, and where each recording stands inside a render pass. Inside a
// multiview subpass a query takes one slot per view, so the slots a query command reaches depend on the subpass the
// recording is in; and drivers index a pass's subpass table by the count of subpasses begun, so a recording moves to
// a next subpass only while its pass has one.
class RecordedPasses {
public:
    explicit RecordedPasses(BlockSource &blocks);
    RecordedPasses(const RecordedPasses &) = delete;
    RecordedPasses &operator=(const RecordedPasses &) = delete;

    [[nodiscard]] Status take(uint64_t pass, uint64_t device, const VkRenderPassCreateInfo &create);
    [[nodiscard]] Status take(uint64_t pass, uint64_t device, const VkRenderPassCreateInfo2 &create);
    void                 forget_pass(uint64_t pass);
    void                 forget_device(uint64_t device);

    [[nodiscard]] Status begin(uint64_t recording, uint64_t pass);
    [[nodiscard]] Status render(uint64_t recording, uint32_t view_mask);
    [[nodiscard]] Status inherit(uint64_t recording, const VkCommandBufferBeginInfo &begin);
    [[nodiscard]] bool   next(uint64_t recording);
    void                 end(uint64_t recording);
    void                 forget_recording(uint64_t recording);
    void                 clear();

    uint32_t views(uint64_t recording) const;
    uint32_t passes() const;
    uint32_t recordings() const;
    bool     invariants_hold() const;

private:
    struct Pass {
        Pass(BlockSource &blocks, uint64_t device);

        GrowableArray<uint32_t> masks_;
        uint64_t                device_;
    };

    struct Recording {
        uint64_t pass_;
        uint32_t subpass_;
        uint32_t mask_;
    };

    Status keep(uint64_t pass, uint64_t device, const uint32_t *masks, uint32_t stride, uint32_t count);
    Status enter(uint64_t recording, uint64_t pass, uint32_t subpass);
    Status stand(uint64_t recording, const Recording &at);

    BlockSource                      &blocks_;
    ObjectPool<Pass>                  pool_;
    KeyedSlots<uint64_t, Pass *>      passes_;
    KeyedSlots<uint64_t, Recording>   recordings_;
};

}

#endif
