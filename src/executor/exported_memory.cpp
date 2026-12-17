#include "executor/exported_memory.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

ExportedMemory::ExportedMemory() : handle_(0u), fd_(-1), pointer_(nullptr), size_(0u), descriptor_mapping_(nullptr)
{
    AV_SCOPE("ExportedMemory::ExportedMemory");
}

ExportedMemory::ExportedMemory(uint64_t handle, int fd, uint8_t *pointer, uint64_t size)
    : handle_(handle), fd_(fd), pointer_(pointer), size_(size), descriptor_mapping_(nullptr)
{
    AV_SCOPE("ExportedMemory::ExportedMemory");
}

void ExportedMemory::map_descriptor_at(uint8_t *mapping)
{
    AV_SCOPE("ExportedMemory::map_descriptor_at");
    pointer_ = mapping;
    descriptor_mapping_ = mapping;
}

bool ExportedMemory::made() const
{
    AV_SCOPE("ExportedMemory::made");
    return handle_ != 0u;
}

uint64_t ExportedMemory::handle() const
{
    AV_SCOPE("ExportedMemory::handle");
    return handle_;
}

int ExportedMemory::fd() const
{
    AV_SCOPE("ExportedMemory::fd");
    return fd_;
}

uint8_t *ExportedMemory::pointer() const
{
    AV_SCOPE("ExportedMemory::pointer");
    return pointer_;
}

uint64_t ExportedMemory::size() const
{
    AV_SCOPE("ExportedMemory::size");
    return size_;
}

uint8_t *ExportedMemory::descriptor_mapping() const
{
    AV_SCOPE("ExportedMemory::descriptor_mapping");
    return descriptor_mapping_;
}

}
