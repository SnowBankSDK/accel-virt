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

// The shape of each render pass and framebuffer, and where each recording stands inside a render pass. Drivers walk a
// begun pass's attachments through its framebuffer's views (an imageless one's through the begin's) and the begin's
// clear values, and index the pass's subpass table by a pipeline's, an inheritance's or a recording's subpass, all by
// the pass's own counts and with asserts only; so whatever names a pass is admitted against the pass's shape. Inside a
// multiview subpass a query takes one slot per view, so the slots a query command reaches depend on the subpass the
// recording is in.
class RecordedPasses {
public:
    explicit RecordedPasses(BlockSource &blocks);
    RecordedPasses(const RecordedPasses &) = delete;
    RecordedPasses &operator=(const RecordedPasses &) = delete;

    [[nodiscard]] Status take(uint64_t pass, uint64_t device, const VkRenderPassCreateInfo &create);
    [[nodiscard]] Status take(uint64_t pass, uint64_t device, const VkRenderPassCreateInfo2 &create);
    [[nodiscard]] bool   frames(const VkFramebufferCreateInfo &create) const;
    [[nodiscard]] Status take(uint64_t framebuffer, uint64_t device, const VkFramebufferCreateInfo &create);
    [[nodiscard]] bool   has_subpass(uint64_t pass, uint32_t subpass) const;
    void                 forget(uint64_t made);
    void                 forget_device(uint64_t device);

    [[nodiscard]] Status begin(uint64_t recording, const VkRenderPassBeginInfo &begin);
    [[nodiscard]] Status render(uint64_t recording, uint32_t view_mask);
    [[nodiscard]] Status inherit(uint64_t recording, const VkCommandBufferBeginInfo &begin);
    [[nodiscard]] bool   next(uint64_t recording);
    void                 end(uint64_t recording);
    void                 forget_recording(uint64_t recording);
    void                 clear();

    uint32_t views(uint64_t recording) const;
    uint32_t passes() const;
    uint32_t framebuffers() const;
    uint32_t recordings() const;
    bool     invariants_hold() const;

private:
    // What a pass holds besides its subpasses: its attachments and the clear values a begin gives, one per attachment
    // up to the last one a load op clears.
    struct Shape {
        uint64_t device_;
        uint32_t attachments_;
        uint32_t cleared_;
    };

    struct Framebuffer {
        uint64_t device_;
        uint32_t attachments_;
        bool     imageless_;
    };

    struct Pass {
        Pass(BlockSource &blocks, const Shape &shape);

        bool frames(const Framebuffer &framebuffer) const;
        bool begun_by(const VkRenderPassBeginInfo &begin, const Framebuffer &framebuffer) const;
        bool located(const VkRenderPassSampleLocationsBeginInfoEXT &locations) const;

        GrowableArray<uint32_t> masks_;
        Shape                   shape_;
    };

    struct Recording {
        uint64_t pass_;
        uint32_t subpass_;
        uint32_t mask_;
    };

    Status keep(uint64_t pass, const Shape &shape, const uint32_t *masks, uint32_t stride, uint32_t count);
    Status enter(uint64_t recording, uint64_t pass, uint32_t subpass);
    Status stand(uint64_t recording, const Recording &at);
    bool   continues(const VkCommandBufferInheritanceInfo &inherited) const;

    BlockSource                         &blocks_;
    ObjectPool<Pass>                     pool_;
    KeyedSlots<uint64_t, Pass *>         passes_;
    KeyedSlots<uint64_t, Framebuffer>    framebuffers_;
    KeyedSlots<uint64_t, Recording>      recordings_;
};

}

#endif
