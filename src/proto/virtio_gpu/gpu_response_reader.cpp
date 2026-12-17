#include "proto/virtio_gpu/gpu_response_reader.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/virtio_gpu/gpu_response.hpp"
#include "proto/wire/wire_reader.hpp"

namespace av {

GpuResponseReader::GpuResponseReader()
    : type_(0u), capset_id_(0u), capset_max_version_(0u), capset_max_size_(0u), map_info_(0u), capset_()
    {
        AV_SCOPE("GpuResponseReader::GpuResponseReader");
    }

Status GpuResponseReader::decode(const uint8_t *bytes, size_t length)
{
    AV_SCOPE("GpuResponseReader::decode");
    WireReader reader(bytes, length);
    GpuResponseReader candidate;
    candidate.type_ = reader.read_u32();
    reader.skip(header_size - 4u);
    if (candidate.type_ == ok_capset_info) {
        candidate.capset_id_ = reader.read_u32();
        candidate.capset_max_version_ = reader.read_u32();
        candidate.capset_max_size_ = reader.read_u32();
        static_cast<void>(reader.read_u32());
    }
    if (candidate.type_ == ok_map_info) {
        candidate.map_info_ = reader.read_u32();
        static_cast<void>(reader.read_u32());
    }
    if (reader.status() != Status::ok) return reader.status();
    if (candidate.type_ == ok_capset &&
        candidate.capset_.decode(bytes + header_size, length - header_size) != Status::ok)
        return Status::malformed;
    *this = candidate;
    return Status::ok;
}

uint32_t          GpuResponseReader::type() const
{
    AV_SCOPE("GpuResponseReader::type");
    return type_;
}
bool              GpuResponseReader::ok() const
{
    AV_SCOPE("GpuResponseReader::ok");
    return type_ >= ok_range_first && type_ < error_range_first;
}

// A host out of memory is told apart from one that refuses the request: the asker gives back memory it keeps spare and
// asks again.
Status GpuResponseReader::verdict() const
{
    AV_SCOPE("GpuResponseReader::verdict");
    if (ok()) return Status::ok;
    return type_ == GpuResponse::err_out_of_memory ? Status::no_memory : Status::not_supported;
}

uint32_t          GpuResponseReader::capset_id() const
{
    AV_SCOPE("GpuResponseReader::capset_id");
    return capset_id_;
}
uint32_t          GpuResponseReader::capset_max_version() const
{
    AV_SCOPE("GpuResponseReader::capset_max_version");
    return capset_max_version_;
}
uint32_t          GpuResponseReader::capset_max_size() const
{
    AV_SCOPE("GpuResponseReader::capset_max_size");
    return capset_max_size_;
}
uint32_t          GpuResponseReader::map_info() const
{
    AV_SCOPE("GpuResponseReader::map_info");
    return map_info_;
}
const CapsetInfo &GpuResponseReader::capset() const
{
    AV_SCOPE("GpuResponseReader::capset");
    return capset_;
}

}
