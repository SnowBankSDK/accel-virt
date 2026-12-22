#include "proto/renderer/copy_surface_message.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/renderer/renderer_message_header.hpp"
#include "proto/wire/wire_reader.hpp"
#include "proto/wire/wire_writer.hpp"

namespace av {

static_assert(CopySurfaceMessage::max_length <= RendererMessageHeader::max_body_length,
              "the most regions a present carries are one datagram");

CopySurfaceMessage::CopySurfaceMessage() : CopySurfaceMessage(SurfacePair())
{
    AV_SCOPE("CopySurfaceMessage::CopySurfaceMessage");
}

CopySurfaceMessage::CopySurfaceMessage(const SurfacePair &surfaces) : surfaces_(surfaces), count_(0u), regions_{}
{
    AV_SCOPE("CopySurfaceMessage::CopySurfaceMessage");
}

Status CopySurfaceMessage::append(const PresentRegion &region)
{
    AV_SCOPE("CopySurfaceMessage::append");
    if (region.width() == 0u || region.height() == 0u) return Status::invalid_parameter;
    if (count_ == max_regions) return Status::no_space;
    regions_[count_++] = region;
    return Status::ok;
}

const SurfacePair &CopySurfaceMessage::surfaces() const
{
    AV_SCOPE("CopySurfaceMessage::surfaces");
    return surfaces_;
}

const PresentRegion *CopySurfaceMessage::regions() const
{
    AV_SCOPE("CopySurfaceMessage::regions");
    return regions_;
}

uint32_t CopySurfaceMessage::count() const
{
    AV_SCOPE("CopySurfaceMessage::count");
    return count_;
}

size_t CopySurfaceMessage::encoded_length() const
{
    AV_SCOPE("CopySurfaceMessage::encoded_length");
    return fixed_size + size_t{count_} * PresentRegion::encoded_size;
}

Status CopySurfaceMessage::encode(uint8_t *bytes, size_t capacity) const
{
    AV_SCOPE("CopySurfaceMessage::encode");
    if (capacity < encoded_length()) return Status::too_large;
    if (!surfaces_.names() || count_ == 0u) return Status::invalid_parameter;
    WireWriter writer(bytes, capacity);
    writer.write_u64(surfaces_.source());
    writer.write_u64(surfaces_.destination());
    writer.write_u32(count_);
    writer.write_u32(0u);
    for (uint32_t index = 0u; index < count_; index++) regions_[index].write(writer);
    return writer.status();
}

Status CopySurfaceMessage::decode(const uint8_t *bytes, size_t length, uint32_t descriptor_count)
{
    AV_SCOPE("CopySurfaceMessage::decode");
    if (descriptor_count != descriptors) return Status::malformed;
    WireReader     reader(bytes, length);
    const uint64_t source = reader.read_u64();
    const uint64_t destination = reader.read_u64();
    const uint32_t count = reader.read_u32();
    reader.expect_zero(sizeof(uint32_t));
    if (reader.status() != Status::ok) return reader.status();
    CopySurfaceMessage candidate(SurfacePair(source, destination));
    if (!candidate.surfaces_.names() || count == 0u || count > max_regions ||
        length != fixed_size + size_t{count} * PresentRegion::encoded_size)
        return Status::malformed;
    for (; candidate.count_ < count; candidate.count_++)
        if (candidate.regions_[candidate.count_].decode(reader) != Status::ok) return Status::malformed;
    *this = candidate;
    return Status::ok;
}

}
