#include "device/memory/blob_window.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

BlobWindow::BlobWindow()
    : pointers_(nullptr), lengths_(nullptr), starts_(nullptr), extents_(0u), length_(0u), stride_(0u), last_(0u)
{
    AV_SCOPE("BlobWindow::BlobWindow");
}

BlobWindow::BlobWindow(void *const *pointers, const uint64_t *lengths, uint32_t extents, uint64_t length)
    : BlobWindow(pointers, lengths, nullptr, extents, length)
{
    AV_SCOPE("BlobWindow::BlobWindow");
}

BlobWindow::BlobWindow(void *const *pointers, const uint64_t *lengths, const uint64_t *starts, uint32_t extents,
                       uint64_t length)
    : pointers_(pointers), lengths_(lengths), starts_(starts), extents_(extents), length_(length), stride_(0u), last_(0u)
{
    AV_SCOPE("BlobWindow::BlobWindow");
    stride_ = uniform_stride();
}

uint64_t BlobWindow::uniform_stride() const
{
    AV_SCOPE("BlobWindow::uniform_stride");
    if (extents_ == 0u || lengths_ == nullptr) return 0u;
    const uint64_t stride = lengths_[0];
    for (uint32_t extent = 1u; extent + 1u < extents_; extent++)
        if (lengths_[extent] != stride) return 0u;
    return lengths_[extents_ - 1u] <= stride ? stride : 0u;
}

uint32_t BlobWindow::locate(uint64_t offset, uint64_t &start, uint32_t &visited) const
{
    AV_SCOPE("BlobWindow::locate");
    visited = 1u;
    if (stride_ != 0u) {
        const uint64_t extent = offset / stride_;
        start = extent * stride_;
        return static_cast<uint32_t>(extent);
    }
    // A hint, not state: a racing reader of a shared window at worst starts the search over.
    uint32_t extent = __atomic_load_n(&last_, __ATOMIC_RELAXED);
    if (offset < starts_[extent] || offset - starts_[extent] >= lengths_[extent])
        extent = search(offset, visited);
    start = starts_[extent];
    return extent;
}

uint32_t BlobWindow::search(uint64_t offset, uint32_t &visited) const
{
    AV_SCOPE("BlobWindow::search");
    uint32_t low = 0u;
    uint32_t high = extents_;
    while (high - low > 1u) {
        const uint32_t middle = low + (high - low) / 2u;
        visited++;
        if (starts_[middle] <= offset) low = middle;
        else high = middle;
    }
    return low;
}

void BlobWindow::remember(uint32_t extent) const
{
    AV_SCOPE("BlobWindow::remember");
    if (stride_ == 0u && __atomic_load_n(&last_, __ATOMIC_RELAXED) != extent)
        __atomic_store_n(&last_, extent, __ATOMIC_RELAXED);
}

uint64_t BlobWindow::length() const
{
    AV_SCOPE("BlobWindow::length");
    return length_;
}

uint32_t BlobWindow::extents() const
{
    AV_SCOPE("BlobWindow::extents");
    return extents_;
}

void *BlobWindow::extent(uint32_t index, uint64_t &bytes) const
{
    AV_SCOPE("BlobWindow::extent");
    bytes = index < extents_ ? lengths_[index] : 0u;
    return index < extents_ ? pointers_[index] : nullptr;
}

bool BlobWindow::contains(uint64_t offset, size_t count) const
{
    AV_SCOPE("BlobWindow::contains");
    if (offset > length_ || count > length_ - offset) return false;
    // A ragged window made without its starts cannot be searched, so it refuses everything but an empty access.
    return count == 0u || stride_ != 0u || starts_ != nullptr;
}

Status BlobWindow::read(uint64_t offset, uint8_t *bytes, size_t count) const
{
    AV_SCOPE("BlobWindow::read");
    if (!contains(offset, count)) return Status::invalid_parameter;
    walk(offset, count, [bytes](const uint8_t *source, size_t done, size_t chunk) {
        __builtin_memcpy(bytes + done, source, chunk);
    });
    return Status::ok;
}

Status BlobWindow::write(uint64_t offset, const uint8_t *bytes, size_t count) const
{
    AV_SCOPE("BlobWindow::write");
    if (!contains(offset, count)) return Status::invalid_parameter;
    walk(offset, count, [bytes](uint8_t *destination, size_t done, size_t chunk) {
        __builtin_memcpy(destination, bytes + done, chunk);
    });
    return Status::ok;
}

uint64_t *BlobWindow::word(uint64_t offset) const
{
    AV_SCOPE("BlobWindow::word");
    if (!contains(offset, sizeof(uint64_t))) return nullptr;
    uint64_t *found = nullptr;
    walk(offset, sizeof(uint64_t), [&found](uint8_t *at, size_t, size_t chunk) {
        if (chunk == sizeof(uint64_t) && reinterpret_cast<uintptr_t>(at) % alignof(uint64_t) == 0u)
            found = reinterpret_cast<uint64_t *>(at);
    });
    return found;
}

Status BlobWindow::load_u64(uint64_t offset, uint64_t &value) const
{
    AV_SCOPE("BlobWindow::load_u64");
    const uint64_t *const field = word(offset);
    if (field == nullptr) return Status::invalid_parameter;
    value = __atomic_load_n(field, __ATOMIC_ACQUIRE);
    return Status::ok;
}

Status BlobWindow::store_u64(uint64_t offset, uint64_t value) const
{
    AV_SCOPE("BlobWindow::store_u64");
    uint64_t *const field = word(offset);
    if (field == nullptr) return Status::invalid_parameter;
    __atomic_store_n(field, value, __ATOMIC_RELEASE);
    return Status::ok;
}

bool BlobWindow::invariants_hold() const
{
    AV_SCOPE("BlobWindow::invariants_hold");
    if (extents_ != 0u && (pointers_ == nullptr || lengths_ == nullptr)) return false;
    if (length_ != 0u && stride_ == 0u && starts_ == nullptr) return false;
    if (stride_ != uniform_stride() || !starts_hold()) return false;
    uint64_t sum = 0u;
    for (uint32_t extent = 0u; extent < extents_; extent++) sum += lengths_[extent];
    return sum == length_;
}

bool BlobWindow::starts_hold() const
{
    AV_SCOPE("BlobWindow::starts_hold");
    if (starts_ == nullptr) return true;
    uint64_t start = 0u;
    for (uint32_t extent = 0u; extent < extents_; extent++) {
        if (starts_[extent] != start) return false;
        start += lengths_[extent];
    }
    return true;
}

}
