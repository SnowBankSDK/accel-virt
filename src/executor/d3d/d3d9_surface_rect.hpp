#ifndef AV_D3D9_SURFACE_RECT_HPP
#define AV_D3D9_SURFACE_RECT_HPP

#include "proto/generated/d3d9/d3d9_wire_types.h"

#include <stdint.h>

namespace av {

class D3d9SurfaceRect {
public:
    explicit D3d9SurfaceRect(const d3d9proto::Rect &rect);

    bool fits(uint32_t width, uint32_t height) const;

private:
    d3d9proto::Rect rect_;
};

}

#endif
