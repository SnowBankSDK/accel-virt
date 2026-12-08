#include "executor/vulkan/push_constant_layouts.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr uint32_t word_bytes = 4u;
constexpr uint32_t stage_bits = 32u;

}

PushConstantLayouts::PushConstantLayouts(BlockSource &blocks) : layouts_(blocks, Pool::paged), limit_(0u)
{
    AV_SCOPE("PushConstantLayouts::PushConstantLayouts");
}

void PushConstantLayouts::limit(uint32_t bytes)
{
    AV_SCOPE("PushConstantLayouts::limit");
    limit_ = bytes;
}

// A driver uploads a layout's constants up to the end of its furthest range (radv_flush_constants copies them out of a
// buffer of the device's push constant size), so a layout's ranges are words inside that size
// (VUID-VkPushConstantRange-offset-00294, -offset-00295, -size-00296, -size-00297, -size-00298).
bool PushConstantLayouts::fits(const VkPushConstantRange *ranges, uint32_t count) const
{
    AV_SCOPE("PushConstantLayouts::fits");
    if (count > most_ranges || (count != 0u && ranges == nullptr)) return false;
    for (uint32_t at = 0u; at < count; at++) {
        const VkPushConstantRange &range = ranges[at];
        if (range.stageFlags == 0u || range.size == 0u || range.offset % word_bytes != 0u ||
            range.size % word_bytes != 0u || uint64_t{range.offset} + range.size > limit_)
            return false;
    }
    return true;
}

Status PushConstantLayouts::take(uint64_t layout, uint64_t device, const VkPushConstantRange *ranges, uint32_t count)
{
    AV_SCOPE("PushConstantLayouts::take");
    if (layout == 0u || count > most_ranges || (ranges == nullptr && count != 0u)) return Status::invalid_parameter;
    Layout kept = {};
    kept.device_ = device;
    kept.count_ = count;
    for (uint32_t at = 0u; at < count; at++) kept.ranges_[at] = ranges[at];
    Layout *const known = layouts_.find(layout);
    if (known != nullptr) {
        *known = kept;
        return Status::ok;
    }
    uint32_t slot = 0u;
    return layouts_.insert(layout, kept, slot);
}

void PushConstantLayouts::forget(uint64_t layout)
{
    AV_SCOPE("PushConstantLayouts::forget");
    static_cast<void>(layouts_.erase(layout));
}

void PushConstantLayouts::forget_device(uint64_t device)
{
    AV_SCOPE("PushConstantLayouts::forget_device");
    layouts_.erase_if([device](uint64_t, Layout &layout) { return layout.device_ == device; });
}

bool PushConstantLayouts::Layout::covers(VkShaderStageFlags stage, uint64_t begin, uint64_t end) const
{
    AV_SCOPE("PushConstantLayouts::Layout::covers");
    for (uint32_t at = 0u; at < count_; at++) {
        const VkPushConstantRange &range = ranges_[at];
        if ((range.stageFlags & stage) != 0u && range.offset <= begin && end <= uint64_t{range.offset} + range.size)
            return true;
    }
    return false;
}

bool PushConstantLayouts::admits(uint64_t layout, VkShaderStageFlags stages, uint32_t offset, uint32_t size) const
{
    AV_SCOPE("PushConstantLayouts::admits");
    const Layout *const known = layouts_.find(layout);
    const uint64_t      end = uint64_t{offset} + size;
    if (known == nullptr || offset % word_bytes != 0u || size % word_bytes != 0u || end > limit_) return false;
    for (uint32_t bit = 0u; bit < stage_bits; bit++) {
        const VkShaderStageFlags stage = VkShaderStageFlags{1u} << bit;
        if ((stages & stage) != 0u && !known->covers(stage, offset, end)) return false;
    }
    return true;
}

uint32_t PushConstantLayouts::count() const
{
    AV_SCOPE("PushConstantLayouts::count");
    return layouts_.count();
}

bool PushConstantLayouts::invariants_hold() const
{
    AV_SCOPE("PushConstantLayouts::invariants_hold");
    bool sound = layouts_.invariants_hold();
    layouts_.for_each([&sound](uint64_t, const Layout &layout) { sound = sound && layout.count_ <= most_ranges; });
    return sound;
}

}
