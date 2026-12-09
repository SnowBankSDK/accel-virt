#include "executor/sharing/shared_payload.hpp"

#include "core/trace/function_scope.hpp"
#include "device/abi/av_executor.h"

namespace av {

SharedPayload::SharedPayload() : descriptor_(), exporter_(), extent_(0u), handle_kind_(0u)
{
    AV_SCOPE("SharedPayload::SharedPayload");
}

void SharedPayload::keep(uint32_t handle_kind, OwnedFd &descriptor, const DriverUuids &exporter)
{
    AV_SCOPE("SharedPayload::keep");
    extent_ = descriptor.extent();
    handle_kind_ = handle_kind;
    exporter_ = exporter;
    descriptor_.hold(descriptor.take());
}

void SharedPayload::adopt(SharedPayload &from)
{
    AV_SCOPE("SharedPayload::adopt");
    keep(from.handle_kind_, from.descriptor_, from.exporter_);
    extent_ = from.extent_;
    from.drop();
}

void SharedPayload::drop()
{
    AV_SCOPE("SharedPayload::drop");
    descriptor_.close();
    exporter_ = DriverUuids();
    extent_ = 0u;
    handle_kind_ = 0u;
}

bool SharedPayload::held() const
{
    AV_SCOPE("SharedPayload::held");
    return descriptor_.held();
}

uint32_t SharedPayload::handle_kind() const
{
    AV_SCOPE("SharedPayload::handle_kind");
    return handle_kind_;
}

uint64_t SharedPayload::extent() const
{
    AV_SCOPE("SharedPayload::extent");
    return extent_;
}

int SharedPayload::dma_buf() const
{
    AV_SCOPE("SharedPayload::dma_buf");
    return handle_kind_ == AV_SHARED_HANDLE_DMA_BUF ? descriptor_.fd() : -1;
}

// An OPAQUE_FD payload may only be imported by a driver whose driverUUID and deviceUUID are its exporter's: the
// Vulkan specification's external semaphore and memory handle types compatibility tables, EXT_external_objects_fd
// for GL and cl_khr_external_semaphore and cl_khr_external_memory for OpenCL say so, and anything else is invalid
// usage. NVIDIA 620 refuses such a semaphore import and then every later one of the device until the semaphore it
// was refused into is destroyed, so no importer is handed the descriptor of another driver or device.
int SharedPayload::opaque_for(const DriverUuids &importer) const
{
    AV_SCOPE("SharedPayload::opaque_for");
    return handle_kind_ == AV_SHARED_HANDLE_OPAQUE_FD && exporter_.same(importer) ? descriptor_.fd() : -1;
}

}
