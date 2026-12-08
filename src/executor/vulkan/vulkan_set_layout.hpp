#ifndef AV_VULKAN_SET_LAYOUT_HPP
#define AV_VULKAN_SET_LAYOUT_HPP

#include "core/support/growable_array.hpp"
#include "core/support/status.hpp"

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

class BlockSource;

class VulkanSetLayout {
public:
    struct Place {
        uint32_t binding_;
        uint32_t element_;
    };

    VulkanSetLayout(BlockSource &blocks, uint64_t device);
    VulkanSetLayout(const VulkanSetLayout &) = delete;
    VulkanSetLayout &operator=(const VulkanSetLayout &) = delete;

    [[nodiscard]] Status take(const VkDescriptorSetLayoutCreateInfo &create);
    [[nodiscard]] bool   admits(const VkWriteDescriptorSet &write, uint32_t variable) const;
    [[nodiscard]] bool   admits(const VkCopyDescriptorSet &copy, uint32_t variable, const VulkanSetLayout &source,
                                uint32_t source_variable) const;
    [[nodiscard]] bool   admits(const VkDescriptorUpdateTemplateEntry &entry, uint32_t variable) const;
    [[nodiscard]] bool   settle(Place &at, uint32_t variable) const;
    [[nodiscard]] bool   next(Place &at, uint32_t variable) const;
    bool                 fixes(uint32_t binding) const;
    bool                 holds(uint32_t binding) const;
    bool                 holds_handles(uint32_t binding) const;
    bool                 matches(const VulkanSetLayout &other) const;
    bool                 pushed() const;
    bool                 varies() const;
    uint32_t             most_variable() const;
    bool                 variable_binding(uint32_t &binding) const;
    void                 occupy(uint64_t bytes);
    bool                 footprint(uint64_t &bytes) const;
    uint64_t             descriptors_of(VkDescriptorType type) const;
    uint32_t             dynamics() const;
    [[nodiscard]] bool   dynamic_slot(const Place &at, uint32_t &slot) const;
    uint64_t             device() const;
    void                 retain();
    [[nodiscard]] bool   release();
    uint32_t             users() const;

    bool invariants_hold() const;

private:
    struct Binding {
        uint32_t                 binding_;
        uint32_t                 count_;
        VkDescriptorType         type_;
        VkShaderStageFlags       stages_;
        VkDescriptorBindingFlags flags_;
        uint32_t                 mutable_;
        bool                     immutable_;
    };

    [[nodiscard]] Status bind(const VkDescriptorSetLayoutBinding &named, VkDescriptorBindingFlags flags,
                              const VkMutableDescriptorTypeListEXT *list);
    [[nodiscard]] Status order();
    void                 sift(uint32_t root, uint32_t end);
    uint32_t             index_of(uint32_t binding) const;
    uint32_t             count_of(uint32_t index, uint32_t variable) const;
    bool                 alike(const Binding &first, const Binding &second) const;
    bool                 takes(uint32_t index, VkDescriptorType type) const;
    bool                 reaches(const Place &at, uint32_t count, uint32_t variable) const;
    bool                 four_aligned(uint32_t first, uint32_t second, uint32_t third) const;

    GrowableArray<Binding> bindings_;
    uint64_t               device_;
    uint64_t               footprint_;
    uint32_t               users_;
    bool                   pushed_;
    bool                   buffered_;
};

}

#endif
