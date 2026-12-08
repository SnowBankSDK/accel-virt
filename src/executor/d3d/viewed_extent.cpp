#include "executor/d3d/viewed_extent.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr uint32_t cube_faces = 6u;

}

ViewedExtent::ViewedExtent(uint32_t dimension, uint64_t bytes, uint32_t mips, uint32_t layers, uint32_t depth,
                           uint32_t planes)
    : dimension_(dimension), bytes_(bytes), mips_(mips), layers_(layers), depth_(depth), planes_(planes)
{
    AV_SCOPE("ViewedExtent::ViewedExtent");
}

bool ViewedExtent::holds_elements(uint64_t first, uint64_t count, uint64_t element_bytes) const
{
    AV_SCOPE("ViewedExtent::holds_elements");
    if (element_bytes == 0u) return false;
    const uint64_t elements = bytes_ / element_bytes;
    return first <= elements && count <= elements - first;
}

bool ViewedExtent::holds_range(uint32_t first, uint32_t count, uint32_t total) const
{
    AV_SCOPE("ViewedExtent::holds_range");
    return first < total && count != 0u && (count == remaining || count <= total - first);
}

bool ViewedExtent::holds(const Members &members, const uint32_t *args) const
{
    AV_SCOPE("ViewedExtent::holds");
    if (members.dimension_ != dimension_) return false;
    const uint32_t mip = members.mip_ == absent ? 0u : args[members.mip_];
    const uint32_t mips = members.mips_ == absent ? 1u : args[members.mips_];
    if (!holds_range(mip, mips, mips_)) return false;
    if (members.plane_ != absent && args[members.plane_] >= planes_) return false;
    return holds_slices(members, args, mip);
}

bool ViewedExtent::holds_slices(const Members &members, const uint32_t *args, uint32_t mip) const
{
    AV_SCOPE("ViewedExtent::holds_slices");
    const uint32_t first = members.slice_ == absent ? 0u : args[members.slice_];
    const uint32_t count = members.slices_ == absent ? 1u : args[members.slices_];
    switch (members.span_) {
    case Span::cube: return layers_ >= cube_faces;
    case Span::cubes:
        if (first >= layers_ || count == 0u) return false;
        if (count == remaining) return (layers_ - first) >= cube_faces && (layers_ - first) % cube_faces == 0u;
        return count <= (layers_ - first) / cube_faces;
    case Span::depth: {
        const uint32_t deep = mip < 32u && (depth_ >> mip) != 0u ? depth_ >> mip : 1u;
        return holds_range(first, count, deep);
    }
    default: return holds_range(first, count, layers_);
    }
}

}
