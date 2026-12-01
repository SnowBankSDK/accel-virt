#include "proto/d3d/descriptor_heap_rules.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

DescriptorHeapRules::DescriptorHeapRules(uint32_t type, uint32_t count) : type_(type), count_(count)
{
    AV_SCOPE("DescriptorHeapRules::DescriptorHeapRules");
}

bool DescriptorHeapRules::admits() const
{
    AV_SCOPE("DescriptorHeapRules::admits");
    return type_ < types && count_ <= most_descriptors;
}

}
