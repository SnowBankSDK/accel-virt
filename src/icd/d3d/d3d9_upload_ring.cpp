#include "icd/d3d/d3d9_upload_ring.hpp"

#include "core/trace/function_scope.hpp"

namespace av::d3d {

namespace {

// A draw whose user or system-memory vertices or indices take more than this is refused as out of memory: it would
// keep that much of the session's lease for the rest of the device's life.
constexpr uint64_t most_ring_bytes = uint64_t{256} << 20u;

}

D3d9UploadRing::D3d9UploadRing(uint32_t least_bytes) : least_(least_bytes), id_(0u), bytes_(0u), at_(0u)
{
    AV_SCOPE("D3d9UploadRing::D3d9UploadRing");
}

bool D3d9UploadRing::holds(uint64_t bytes) const
{
    AV_SCOPE("D3d9UploadRing::holds");
    return bytes != 0u && bytes <= most_ring_bytes;
}

bool D3d9UploadRing::outgrown_by(uint64_t bytes) const
{
    AV_SCOPE("D3d9UploadRing::outgrown_by");
    return id_ == 0u || bytes > bytes_;
}

uint32_t D3d9UploadRing::grown_size(uint64_t bytes) const
{
    AV_SCOPE("D3d9UploadRing::grown_size");
    uint64_t size = least_;
    while (size < bytes && size < most_ring_bytes) size *= 2u;
    return static_cast<uint32_t>(size < most_ring_bytes ? size : most_ring_bytes);
}

void D3d9UploadRing::replace(uint32_t id, uint32_t bytes)
{
    AV_SCOPE("D3d9UploadRing::replace");
    id_ = id;
    bytes_ = bytes;
    at_ = bytes;
}

uint32_t D3d9UploadRing::place(uint32_t bytes, uint32_t alignment, bool &discard)
{
    AV_SCOPE("D3d9UploadRing::place");
    uint32_t at = (at_ + alignment - 1u) / alignment * alignment;
    discard = at > bytes_ || bytes > bytes_ - at;
    if (discard) at = 0u;
    at_ = at + bytes;
    return at;
}

uint32_t D3d9UploadRing::id() const
{
    AV_SCOPE("D3d9UploadRing::id");
    return id_;
}

uint32_t D3d9UploadRing::bytes() const
{
    AV_SCOPE("D3d9UploadRing::bytes");
    return bytes_;
}

bool D3d9UploadRing::invariants_hold() const
{
    AV_SCOPE("D3d9UploadRing::invariants_hold");
    return at_ <= bytes_ && bytes_ <= most_ring_bytes && (id_ != 0u || bytes_ == 0u);
}

}
