#include "executor/opencl/cl_read_ahead.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/host_object_registry.hpp"
#include "proto/generated/opencl/cl_dispatch_server.h"

namespace av {

namespace {

uint64_t key_of(cl_mem memory)
{
    AV_SCOPE("key_of");
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(memory));
}

}

ClReadAhead::ClReadAhead(const KeyedSlots<uint64_t, uint64_t> &shares,
                         const HostObjectRegistry<uint64_t, clproto::HandleKind, void *> &handles)
    : shares_(shares), handles_(handles), bytes_(), queue_(nullptr), buffer_(nullptr), offset_(0u), held_(0u)
{
    AV_SCOPE("ClReadAhead::ClReadAhead");
}

bool ClReadAhead::read(cl_command_queue queue, cl_mem buffer, size_t offset, size_t size, void *into, cl_int &result)
{
    AV_SCOPE("ClReadAhead::read");
    if (size == 0u || size > cache_bytes || into == nullptr) return false;
    if (held_ != 0u && queue == queue_ && buffer == buffer_ && offset >= offset_ && size <= held_ &&
        offset - offset_ <= held_ - size) {
        __builtin_memcpy(into, bytes_.bytes() + (offset - offset_), size);
        result = CL_SUCCESS;
        return true;
    }
    forget();
    if (!ordered_alone(queue) || written_elsewhere(buffer)) return false;
    size_t total = 0u;
    if (::clGetMemObjectInfo(buffer, CL_MEM_SIZE, sizeof total, &total, nullptr) != CL_SUCCESS || offset >= total)
        return false;
    const size_t span = total - offset < cache_bytes ? total - offset : cache_bytes;
    if (span <= size) return false;
    if (!bytes_.reserve(span) ||
        ::clEnqueueReadBuffer(queue, buffer, CL_TRUE, offset, span, bytes_.bytes(), 0u, nullptr, nullptr) != CL_SUCCESS)
        return false;
    queue_ = queue;
    buffer_ = buffer;
    offset_ = offset;
    held_ = span;
    __builtin_memcpy(into, bytes_.bytes(), size);
    result = CL_SUCCESS;
    return true;
}

// An import a share holds is rendered into by another API, and a buffer over host memory in place (the guest's arena
// or another API's blob) is written by the guest with no command at all; a sub-buffer is the memory it is cut from.
bool ClReadAhead::written_elsewhere(cl_mem buffer) const
{
    AV_SCOPE("ClReadAhead::written_elsewhere");
    cl_mem parent = nullptr;
    if (::clGetMemObjectInfo(buffer, CL_MEM_ASSOCIATED_MEMOBJECT, sizeof parent, &parent, nullptr) != CL_SUCCESS)
        return true;
    cl_mem const whole = parent != nullptr ? parent : buffer;
    cl_mem_flags flags = 0u;
    if (::clGetMemObjectInfo(whole, CL_MEM_FLAGS, sizeof flags, &flags, nullptr) != CL_SUCCESS) return true;
    return (flags & CL_MEM_USE_HOST_PTR) != 0u || shares_.find(key_of(buffer)) != nullptr ||
           shares_.find(key_of(whole)) != nullptr;
}

// A blocking read on an in-order queue follows every command before it there. Work on a second queue of the session
// (a device queue too) may still write the buffer after the read, and the guest may learn that it finished from an
// event's status alone, which is no command and so forgets nothing.
bool ClReadAhead::ordered_alone(cl_command_queue queue) const
{
    AV_SCOPE("ClReadAhead::ordered_alone");
    if (handles_.count_kinds(clproto::HandleKind::command_queue, clproto::HandleKind::command_queue) != 1u)
        return false;
    cl_command_queue_properties properties = 0u;
    return ::clGetCommandQueueInfo(queue, CL_QUEUE_PROPERTIES, sizeof properties, &properties, nullptr) ==
               CL_SUCCESS &&
           (properties & CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE) == 0u;
}

void ClReadAhead::forget()
{
    AV_SCOPE("ClReadAhead::forget");
    held_ = 0u;
    queue_ = nullptr;
    buffer_ = nullptr;
}

void ClReadAhead::use_host_ram(ByteLedger *ledger)
{
    AV_SCOPE("ClReadAhead::use_host_ram");
    bytes_.bind(ledger);
}

void ClReadAhead::release_staging()
{
    AV_SCOPE("ClReadAhead::release_staging");
    forget();
    bytes_.release();
}

}
