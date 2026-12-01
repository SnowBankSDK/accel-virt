#include "icd/opencl/cl_kernel_args.hpp"

#include "core/trace/function_scope.hpp"

namespace av::clicd {

ClKernelArgs::ClKernelArgs(BlockSource &memory) : args_(memory, Pool::paged), bytes_(memory, Pool::paged)
{
    AV_SCOPE("ClKernelArgs::ClKernelArgs");
}

Status ClKernelArgs::place(const Arg &arg)
{
    AV_SCOPE("ClKernelArgs::place");
    for (uint32_t position = 0u; position < args_.size(); ++position) {
        if (args_.at(position).index_ != arg.index_) continue;
        args_.at(position) = arg;
        return Status::ok;
    }
    return args_.append(arg);
}

Status ClKernelArgs::set_value(uint32_t index, const void *value, size_t bytes)
{
    AV_SCOPE("ClKernelArgs::set_value");
    if (value == nullptr || bytes == 0u || bytes > 0x10000u) return Status::invalid_parameter;
    const uint32_t offset = bytes_.size();
    const uint8_t *from = static_cast<const uint8_t *>(value);
    for (size_t at = 0u; at < bytes; ++at) {
        const Status kept = bytes_.append(from[at]);
        if (kept != Status::ok) {
            bytes_.truncate(offset);
            return kept;
        }
    }
    const Status placed = place(Arg{index, Kind::value, offset, static_cast<uint32_t>(bytes), nullptr});
    if (placed != Status::ok) bytes_.truncate(offset);
    return placed;
}

Status ClKernelArgs::set_object(uint32_t index, ClObject *object)
{
    AV_SCOPE("ClKernelArgs::set_object");
    if (object == nullptr) return Status::invalid_parameter;
    return place(Arg{index, Kind::object, 0u, 0u, object});
}

Status ClKernelArgs::set_local(uint32_t index, size_t bytes)
{
    AV_SCOPE("ClKernelArgs::set_local");
    if (bytes == 0u || bytes > 0xffffffffu) return Status::invalid_parameter;
    return place(Arg{index, Kind::local, 0u, static_cast<uint32_t>(bytes), nullptr});
}

uint32_t ClKernelArgs::count() const
{
    AV_SCOPE("ClKernelArgs::count");
    return args_.size();
}

const ClKernelArgs::Arg &ClKernelArgs::at(uint32_t position) const
{
    AV_SCOPE("ClKernelArgs::at");
    return args_.at(position);
}

const uint8_t *ClKernelArgs::bytes_of(const Arg &arg) const
{
    AV_SCOPE("ClKernelArgs::bytes_of");
    return arg.kind_ == Kind::value ? &bytes_.at(0u) + arg.offset_ : nullptr;
}

bool ClKernelArgs::invariants_hold() const
{
    AV_SCOPE("ClKernelArgs::invariants_hold");
    for (uint32_t position = 0u; position < args_.size(); ++position) {
        const Arg &arg = args_.at(position);
        if (arg.kind_ == Kind::value && static_cast<uint64_t>(arg.offset_) + arg.bytes_ > bytes_.size()) return false;
        if (arg.kind_ == Kind::object && arg.object_ == nullptr) return false;
        for (uint32_t other = 0u; other < position; ++other)
            if (args_.at(other).index_ == arg.index_) return false;
    }
    return true;
}

}
