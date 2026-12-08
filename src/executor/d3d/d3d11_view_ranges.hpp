#ifndef AV_D3D11_VIEW_RANGES_HPP
#define AV_D3D11_VIEW_RANGES_HPP

#include "executor/d3d/viewed_extent.hpp"
#include "proto/generated/d3d/d3d_wire_types.h"

#include <stdint.h>

struct ID3D11Resource;

namespace av {

class D3d11ViewRanges {
public:
    explicit D3d11ViewRanges(ID3D11Resource &resource);

    bool admits_shader_resource(const d3dproto::ViewDesc &desc) const;
    bool admits_render_target(const d3dproto::ViewDesc &desc) const;
    bool admits_depth_stencil(const d3dproto::ViewDesc &desc) const;
    bool admits_unordered_access(const d3dproto::ViewDesc &desc) const;

private:
    bool admits(const ViewedExtent::Members *shapes, uint32_t count, const d3dproto::ViewDesc &desc, bool raw) const;

    uint32_t     stride_;
    ViewedExtent extent_;
};

}

#endif
