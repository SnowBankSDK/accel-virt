#ifndef AV_RESOURCE_SIZE_LIMIT_HPP
#define AV_RESOURCE_SIZE_LIMIT_HPP

#include <stdint.h>

namespace av::d3d {

struct ResourceShape {
    bool     buffer_;
    bool     volume_;
    uint32_t format_;
    uint32_t width_;
    uint32_t height_;
    uint32_t depth_;
    uint32_t mips_;
    uint32_t layers_;
};

class ResourceSizeLimit {
public:
    explicit ResourceSizeLimit(uint64_t bytes);

    bool exceeded_by(const ResourceShape &shape) const;

private:
    uint64_t bytes_;
};

}

#endif
