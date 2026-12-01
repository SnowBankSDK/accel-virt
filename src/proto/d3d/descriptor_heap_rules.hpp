#ifndef AV_DESCRIPTOR_HEAP_RULES_HPP
#define AV_DESCRIPTOR_HEAP_RULES_HPP

#include <stdint.h>

namespace av {

class DescriptorHeapRules {
public:
    static constexpr uint32_t types = 4u;
    static constexpr uint32_t most_descriptors = 1000000u;

    DescriptorHeapRules(uint32_t type, uint32_t count);

    bool admits() const;

private:
    uint32_t type_;
    uint32_t count_;
};

}

#endif
