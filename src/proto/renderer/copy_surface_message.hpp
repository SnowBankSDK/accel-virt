#ifndef AV_COPY_SURFACE_MESSAGE_HPP
#define AV_COPY_SURFACE_MESSAGE_HPP

#include "core/support/status.hpp"
#include "proto/dma/present_region.hpp"
#include "proto/resources/surface_pair.hpp"
#include "proto/virtio_gpu/queued_present_request.hpp"

#include <stddef.h>
#include <stdint.h>

namespace av {

class CopySurfaceMessage {
public:
    static constexpr size_t   fixed_size = 24u;
    static constexpr uint32_t max_regions = QueuedPresentRequest::max_regions;
    static constexpr size_t   max_length = fixed_size + size_t{max_regions} * PresentRegion::encoded_size;
    static constexpr uint32_t descriptors = 0u;

    CopySurfaceMessage();
    explicit CopySurfaceMessage(const SurfacePair &surfaces);

    [[nodiscard]] Status append(const PresentRegion &region);

    const SurfacePair   &surfaces() const;
    const PresentRegion *regions() const;
    uint32_t             count() const;
    size_t               encoded_length() const;

    [[nodiscard]] Status encode(uint8_t *bytes, size_t capacity) const;
    [[nodiscard]] Status decode(const uint8_t *bytes, size_t length, uint32_t descriptor_count);

private:
    SurfacePair   surfaces_;
    uint32_t      count_;
    PresentRegion regions_[max_regions];
};

}

#endif
