#include "executor/d3d/widened_rows.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr uint32_t told_texel = 12u;

}

WidenedRows::WidenedRows() : filled_(0u), texels_{}
{
    AV_SCOPE("WidenedRows::WidenedRows");
}

uint32_t WidenedRows::row_bytes(uint32_t width) const
{
    AV_SCOPE("WidenedRows::row_bytes");
    return width <= most_texels ? width * stored_texel : 0u;
}

const uint8_t *WidenedRows::fill(const uint8_t *from, uint64_t row_pitch, uint32_t width, uint32_t rows, uint32_t fourth)
{
    AV_SCOPE("WidenedRows::fill");
    filled_ = 0u;
    if (from == nullptr || width == 0u || uint64_t{width} * rows > most_texels) return nullptr;
    for (uint32_t row = 0u; row < rows; row++)
        for (uint32_t texel = 0u; texel < width; texel++) {
            uint8_t *const into = texels_ + uint64_t{filled_} * stored_texel;
            __builtin_memcpy(into, from + row * row_pitch + uint64_t{texel} * told_texel, told_texel);
            __builtin_memcpy(into + told_texel, &fourth, sizeof fourth);
            filled_++;
        }
    return texels_;
}

}
