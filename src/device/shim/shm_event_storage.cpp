#include "device/shim/shm_event_storage.hpp"

#include <fcntl.h>

namespace av {

ShmEventStorage::ShmEventStorage(size_t budget) : budget_(budget), taken_(0u), file_(-1) {}

void ShmEventStorage::back_with(int file)
{
    file_ = file;
}

Status ShmEventStorage::reserve(size_t offset, size_t bytes)
{
    const size_t taken = __atomic_load_n(&taken_, __ATOMIC_RELAXED);
    if (bytes > budget_ || taken > budget_ - bytes) return Status::no_space;
    if (fallocate(file_, 0, static_cast<off_t>(offset), static_cast<off_t>(bytes)) != 0) {
        // Every later event would ask again, and a full file system answers slowly.
        __atomic_store_n(&taken_, budget_, __ATOMIC_RELAXED);
        return Status::no_space;
    }
    __atomic_fetch_add(&taken_, bytes, __ATOMIC_RELAXED);
    return Status::ok;
}

}
