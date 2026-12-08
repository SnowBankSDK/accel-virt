#include "executor/d3d/d3d12_list_type.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr uint32_t list_direct = 0u;
constexpr uint32_t list_bundle = 1u;
constexpr uint32_t list_compute = 2u;
constexpr uint32_t list_copy = 3u;

}

D3d12ListType::D3d12ListType(uint32_t type) : type_(type)
{
    AV_SCOPE("D3d12ListType::D3d12ListType");
}

bool D3d12ListType::admits(Work work) const
{
    AV_SCOPE("D3d12ListType::admits");
    // vkd3d-proton records a list into a command buffer of its type's queue family (transfer-only for copy lists,
    // compute-only for compute lists) and trusts the runtime to keep other work out; a bundle is replayed onto a
    // direct list, the only list that runs one.
    switch (type_) {
    case list_direct: return true;
    case list_bundle: return work != Work::bundles;
    case list_compute: return work == Work::transfer || work == Work::compute;
    case list_copy: return work == Work::transfer;
    default: return false;
    }
}

}
