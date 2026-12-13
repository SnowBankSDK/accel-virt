#include "proto/escape/open_access_record.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/wire/wire_reader.hpp"
#include "proto/wire/wire_writer.hpp"

namespace av {

OpenAccessRecord::OpenAccessRecord() : allocation_(0u), read_only_(0u)
{
    AV_SCOPE("OpenAccessRecord::OpenAccessRecord");
}

OpenAccessRecord::OpenAccessRecord(uint32_t allocation) : allocation_(allocation), read_only_(0u)
{
    AV_SCOPE("OpenAccessRecord::OpenAccessRecord");
}

uint32_t OpenAccessRecord::allocation() const
{
    AV_SCOPE("OpenAccessRecord::allocation");
    return allocation_;
}

bool OpenAccessRecord::read_only() const
{
    AV_SCOPE("OpenAccessRecord::read_only");
    return read_only_ != 0u;
}

OpenAccessRecord OpenAccessRecord::answered(bool read_only) const
{
    AV_SCOPE("OpenAccessRecord::answered");
    OpenAccessRecord answer = *this;
    answer.read_only_ = read_only ? 1u : 0u;
    return answer;
}

Status OpenAccessRecord::encode(uint8_t *bytes, size_t capacity) const
{
    AV_SCOPE("OpenAccessRecord::encode");
    if (capacity < encoded_size) return Status::too_large;
    WireWriter writer(bytes, capacity);
    writer.write_u32(magic);
    writer.write_u32(allocation_);
    writer.write_u32(read_only_);
    writer.write_zeros(4u);
    return writer.status();
}

Status OpenAccessRecord::decode(const uint8_t *bytes, size_t length)
{
    AV_SCOPE("OpenAccessRecord::decode");
    if (bytes == nullptr || length != encoded_size) return Status::malformed;
    WireReader       reader(bytes, length);
    const uint32_t   found_magic = reader.read_u32();
    OpenAccessRecord candidate;
    candidate.allocation_ = reader.read_u32();
    candidate.read_only_ = reader.read_u32();
    reader.expect_zero(4u);
    if (reader.status() != Status::ok) return reader.status();
    if (found_magic != magic || candidate.allocation_ == 0u || candidate.read_only_ > 1u) return Status::malformed;
    *this = candidate;
    return Status::ok;
}

}
