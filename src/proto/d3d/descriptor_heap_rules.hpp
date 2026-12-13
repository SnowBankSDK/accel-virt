#ifndef AV_DESCRIPTOR_HEAP_RULES_HPP
#define AV_DESCRIPTOR_HEAP_RULES_HPP

#include <stdint.h>

namespace av {

class DescriptorHeapRules {
public:
    static constexpr uint32_t types = 4u;
    static constexpr uint32_t most_descriptors = 1000000u;
    // The Direct3D 12 runtime makes no device on a driver at DDI 0102 that reports a smaller sampler heap or
    // fewer sample counts without outputs (DirectX-Specs, Vulkan on 12): the host runtime has to offer both.
    static constexpr uint32_t runtime_fewest_samplers = 4000u;
    static constexpr uint32_t runtime_no_output_sample_counts = 0x1du;

    DescriptorHeapRules(uint32_t type, uint32_t count);

    bool admits() const;

private:
    uint32_t type_;
    uint32_t count_;
};

}

#endif
