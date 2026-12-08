#ifndef AV_ICD_D3D9_UPLOAD_RING_HPP
#define AV_ICD_D3D9_UPLOAD_RING_HPP

#include <stdint.h>

namespace av::d3d {

class D3d9UploadRing {
public:
    explicit D3d9UploadRing(uint32_t least_bytes);

    bool     holds(uint64_t bytes) const;
    bool     outgrown_by(uint64_t bytes) const;
    uint32_t grown_size(uint64_t bytes) const;
    void     replace(uint32_t id, uint32_t bytes);
    uint32_t place(uint32_t bytes, uint32_t alignment, bool &discard);
    uint32_t id() const;
    uint32_t bytes() const;

    bool invariants_hold() const;

private:
    uint32_t least_;
    uint32_t id_;
    uint32_t bytes_;
    uint32_t at_;
};

}

#endif
