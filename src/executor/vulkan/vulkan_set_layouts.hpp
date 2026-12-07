#ifndef AV_VULKAN_SET_LAYOUTS_HPP
#define AV_VULKAN_SET_LAYOUTS_HPP

#include "core/support/growable_array.hpp"
#include "core/support/keyed_slots.hpp"
#include "core/support/object_pool.hpp"
#include "core/support/status.hpp"
#include "executor/vulkan/vulkan_set_layout.hpp"

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

class BlockSource;

class VulkanSetLayouts {
public:
    explicit VulkanSetLayouts(BlockSource &blocks);
    VulkanSetLayouts(const VulkanSetLayouts &) = delete;
    VulkanSetLayouts &operator=(const VulkanSetLayouts &) = delete;

    [[nodiscard]] Status prepare(uint64_t device, const VkDescriptorSetLayoutCreateInfo &create,
                                 VulkanSetLayout *&layout);
    void                 discard(VulkanSetLayout *layout);
    [[nodiscard]] Status take_layout(uint64_t made, VulkanSetLayout *layout);
    [[nodiscard]] Status take_pipeline(uint64_t made, uint64_t device, const VkDescriptorSetLayout *layouts,
                                       uint32_t count);
    [[nodiscard]] Status make_room(uint32_t uses);
    [[nodiscard]] Status take_set(uint64_t set, const VulkanSetLayout &layout, uint32_t variable);
    [[nodiscard]] Status take_template(uint64_t made, const VulkanSetLayout &layout);
    void                 forget(uint64_t made);
    void                 forget_device(uint64_t device);
    void                 clear();

    const VulkanSetLayout *layout(uint64_t made) const;
    const VulkanSetLayout *of_set(uint64_t set, uint32_t &variable) const;
    const VulkanSetLayout *of_template(uint64_t made) const;
    const VulkanSetLayout *of_pipeline(uint64_t pipeline, uint32_t set) const;
    uint32_t               sets_of(uint64_t pipeline) const;
    bool                   binds(uint64_t pipeline, uint32_t first, const VkDescriptorSet *sets, uint32_t count,
                                 uint32_t offsets) const;
    bool                   binds(const VkPipelineLayoutCreateInfo &create, uint32_t first, const VkDescriptorSet *sets,
                                 uint32_t count, uint32_t offsets) const;
    bool                   dynamic_totals(const VkPipelineLayoutCreateInfo &create, uint64_t &uniforms,
                                          uint64_t &storage) const;
    uint32_t               count() const;
    uint32_t               layouts() const;

    bool invariants_hold() const;

private:
    enum class Role : uint8_t { layout, set, update_template };

    struct Use {
        VulkanSetLayout *layout_;
        uint32_t         variable_;
        Role             role_;
    };

    struct Pipeline {
        Pipeline(BlockSource &blocks, uint64_t device);

        GrowableArray<VulkanSetLayout *> sets_;
        uint64_t                         device_;
    };

    [[nodiscard]] Status    use(uint64_t made, const VulkanSetLayout &layout, uint32_t variable, Role role);
    const VulkanSetLayout  *used(uint64_t made, Role role, uint32_t &variable) const;
    bool                    bound(const VulkanSetLayout *expected, VkDescriptorSet set, uint64_t &dynamics) const;
    void                    let_go(VulkanSetLayout *layout);
    void                    let_go(Pipeline *pipeline);

    BlockSource                     &blocks_;
    ObjectPool<VulkanSetLayout>      pool_;
    ObjectPool<Pipeline>             pipeline_pool_;
    KeyedSlots<uint64_t, Use>        uses_;
    KeyedSlots<uint64_t, Pipeline *> pipelines_;
};

}

#endif
