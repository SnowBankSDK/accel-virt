#include "proto/escape/umd_adapter_info.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/wire/wire_reader.hpp"
#include "proto/wire/wire_writer.hpp"

namespace av {

UmdAdapterInfo::UmdAdapterInfo() : luid_(0u), features_(0u), packet_node_(0u)
{
    AV_SCOPE("UmdAdapterInfo::UmdAdapterInfo");
}

UmdAdapterInfo::UmdAdapterInfo(uint64_t luid, uint64_t features, uint32_t packet_node)
    : luid_(luid), features_(features), packet_node_(packet_node)
{
    AV_SCOPE("UmdAdapterInfo::UmdAdapterInfo");
}

uint64_t UmdAdapterInfo::luid() const
{
    AV_SCOPE("UmdAdapterInfo::luid");
    return luid_;
}

bool UmdAdapterInfo::offers(uint64_t feature) const
{
    AV_SCOPE("UmdAdapterInfo::offers");
    return (features_ & feature) != 0u;
}

uint32_t UmdAdapterInfo::packet_node() const
{
    AV_SCOPE("UmdAdapterInfo::packet_node");
    return packet_node_;
}

Status UmdAdapterInfo::encode(uint8_t *bytes, size_t capacity, size_t &written) const
{
    AV_SCOPE("UmdAdapterInfo::encode");
    written = 0u;
    if (capacity < base_size) return Status::too_large;
    WireWriter writer(bytes, capacity);
    writer.write_u64(tag);
    writer.write_u64(luid_);
    if (capacity >= features_size) writer.write_u64(features_);
    if (capacity >= encoded_size) writer.write_u64(packet_node_);
    written = writer.offset();
    return writer.status();
}

Status UmdAdapterInfo::decode(const uint8_t *bytes, size_t length)
{
    AV_SCOPE("UmdAdapterInfo::decode");
    WireReader     reader(bytes, length);
    const uint64_t found_tag = reader.read_u64();
    const uint64_t luid = reader.read_u64();
    if (reader.status() != Status::ok || found_tag != tag) return Status::malformed;
    const uint64_t features = length >= features_size ? reader.read_u64() : 0u;
    const uint64_t packet_node = length >= encoded_size ? reader.read_u64() : 0u;
    if (packet_node > UINT32_MAX) return Status::malformed;
    luid_ = luid;
    features_ = features;
    packet_node_ = static_cast<uint32_t>(packet_node);
    return Status::ok;
}

}
