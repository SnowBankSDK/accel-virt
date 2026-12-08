#include "executor/d3d/d3d9_surface_rect.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

D3d9SurfaceRect::D3d9SurfaceRect(const d3d9proto::Rect &rect) : rect_(rect)
{
    AV_SCOPE("D3d9SurfaceRect::D3d9SurfaceRect");
}

bool D3d9SurfaceRect::fits(uint32_t width, uint32_t height) const
{
    AV_SCOPE("D3d9SurfaceRect::fits");
    return rect_.left >= 0 && rect_.top >= 0 && rect_.right > rect_.left && rect_.bottom > rect_.top &&
           static_cast<uint32_t>(rect_.right) <= width && static_cast<uint32_t>(rect_.bottom) <= height;
}

}
