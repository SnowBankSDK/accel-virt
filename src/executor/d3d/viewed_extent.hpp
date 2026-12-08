#ifndef AV_VIEWED_EXTENT_HPP
#define AV_VIEWED_EXTENT_HPP

#include <stdint.h>

namespace av {

class ViewedExtent {
public:
    static constexpr uint8_t  absent = 0xFFu;
    static constexpr uint32_t remaining = 0xFFFFFFFFu;

    enum class Span : uint8_t { slices, cube, cubes, depth };

    // Where a view description keeps each range, as indices into its members, and the resource dimension it views.
    struct Members {
        uint32_t dimension_;
        uint8_t  mip_;
        uint8_t  mips_;
        uint8_t  slice_;
        uint8_t  slices_;
        uint8_t  plane_;
        Span     span_;
    };

    ViewedExtent(uint32_t dimension, uint64_t bytes, uint32_t mips, uint32_t layers, uint32_t depth, uint32_t planes);

    bool holds_elements(uint64_t first, uint64_t count, uint64_t element_bytes) const;
    bool holds(const Members &members, const uint32_t *args) const;

private:
    bool holds_slices(const Members &members, const uint32_t *args, uint32_t mip) const;
    bool holds_range(uint32_t first, uint32_t count, uint32_t total) const;

    uint32_t dimension_;
    uint64_t bytes_;
    uint32_t mips_;
    uint32_t layers_;
    uint32_t depth_;
    uint32_t planes_;
};

}

#endif
