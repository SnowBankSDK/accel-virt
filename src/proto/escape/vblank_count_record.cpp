#include "proto/escape/vblank_count_record.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/pages/vblank_record.hpp"
#include "proto/wire/wire_reader.hpp"
#include "proto/wire/wire_writer.hpp"

namespace av {

VblankCountRecord::VblankCountRecord()
    : newest_(0u), newest_ns_(0u), reported_(0u), reported_ns_(0u), armed_(0u)
{
    AV_SCOPE("VblankCountRecord::VblankCountRecord");
}

uint64_t VblankCountRecord::newest() const
{
    AV_SCOPE("VblankCountRecord::newest");
    return newest_;
}

uint64_t VblankCountRecord::newest_ns() const
{
    AV_SCOPE("VblankCountRecord::newest_ns");
    return newest_ns_;
}

uint64_t VblankCountRecord::reported() const
{
    AV_SCOPE("VblankCountRecord::reported");
    return reported_;
}

uint64_t VblankCountRecord::reported_ns() const
{
    AV_SCOPE("VblankCountRecord::reported_ns");
    return reported_ns_;
}

uint64_t VblankCountRecord::armed() const
{
    AV_SCOPE("VblankCountRecord::armed");
    return armed_;
}

VblankCountRecord VblankCountRecord::answered(const VblankRecord &newest, const VblankRecord &reported,
                                              uint64_t armed) const
{
    AV_SCOPE("VblankCountRecord::answered");
    VblankCountRecord answer = *this;
    answer.newest_ = newest.sequence();
    answer.newest_ns_ = newest.vblank_ns();
    answer.reported_ = reported.sequence();
    answer.reported_ns_ = reported.vblank_ns();
    answer.armed_ = armed;
    return answer;
}

Status VblankCountRecord::encode(uint8_t *bytes, size_t capacity) const
{
    AV_SCOPE("VblankCountRecord::encode");
    WireWriter writer(bytes, capacity);
    writer.write_u32(magic);
    writer.write_u16(version);
    writer.write_zeros(2u);
    writer.write_u64(newest_);
    writer.write_u64(newest_ns_);
    writer.write_u64(reported_);
    writer.write_u64(reported_ns_);
    writer.write_u64(armed_);
    return writer.status();
}

Status VblankCountRecord::decode(const uint8_t *bytes, size_t length)
{
    AV_SCOPE("VblankCountRecord::decode");
    return read(bytes, length, false);
}

Status VblankCountRecord::read_answer(const uint8_t *bytes, size_t length)
{
    AV_SCOPE("VblankCountRecord::read_answer");
    return read(bytes, length, true);
}

Status VblankCountRecord::read(const uint8_t *bytes, size_t length, bool answered)
{
    AV_SCOPE("VblankCountRecord::read");
    if (length != encoded_size) return Status::malformed;
    WireReader     reader(bytes, length);
    const uint32_t found_magic = reader.read_u32();
    const uint16_t found_version = reader.read_u16();
    reader.expect_zero(2u);
    const uint64_t newest = reader.read_u64();
    const uint64_t newest_ns = reader.read_u64();
    const uint64_t reported = reader.read_u64();
    const uint64_t reported_ns = reader.read_u64();
    const uint64_t armed = reader.read_u64();
    if (reader.status() != Status::ok) return reader.status();
    if (found_magic != magic || found_version != version) return Status::malformed;
    const bool counted = newest != 0u || newest_ns != 0u || reported != 0u || reported_ns != 0u || armed != 0u;
    if (!answered && counted) return Status::malformed;
    newest_ = newest;
    newest_ns_ = newest_ns;
    reported_ = reported;
    reported_ns_ = reported_ns;
    armed_ = armed;
    return Status::ok;
}

}
