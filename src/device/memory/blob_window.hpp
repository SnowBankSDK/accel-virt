#ifndef AV_BLOB_WINDOW_HPP
#define AV_BLOB_WINDOW_HPP

#include "core/support/status.hpp"
#include "core/trace/function_scope.hpp"

#include <stddef.h>
#include <stdint.h>

namespace av {

struct BlobWindowProbe;

class BlobWindow {
public:
    BlobWindow();
    BlobWindow(void *const *pointers, const uint64_t *lengths, uint32_t extents, uint64_t length);
    BlobWindow(void *const *pointers, const uint64_t *lengths, const uint64_t *starts, uint32_t extents, uint64_t length);

    uint64_t length() const;
    uint32_t extents() const;
    void    *extent(uint32_t index, uint64_t &bytes) const;
    [[nodiscard]] Status read(uint64_t offset, uint8_t *bytes, size_t count) const;
    [[nodiscard]] Status write(uint64_t offset, const uint8_t *bytes, size_t count) const;
    [[nodiscard]] Status load_u64(uint64_t offset, uint64_t &value) const;
    [[nodiscard]] Status store_u64(uint64_t offset, uint64_t value) const;

    bool invariants_hold() const;

private:
    bool contains(uint64_t offset, size_t count) const;
    uint64_t *word(uint64_t offset) const;
    uint32_t  locate(uint64_t offset, uint64_t &start, uint32_t &visited) const;
    uint32_t  search(uint64_t offset, uint32_t &visited) const;
    void      remember(uint32_t extent) const;
    uint64_t  uniform_stride() const;
    bool      starts_hold() const;
    template <typename Copy>
    void walk(uint64_t offset, size_t count, Copy copy) const;

    void *const    *pointers_;
    const uint64_t *lengths_;
    const uint64_t *starts_;
    uint32_t        extents_;
    uint64_t        length_;
    uint64_t        stride_;
    mutable uint32_t last_;

    friend struct BlobWindowProbe;
};

template <typename Copy>
void BlobWindow::walk(uint64_t offset, size_t count, Copy copy) const
{
    AV_SCOPE("BlobWindow::walk");
    if (count == 0u) return;
    uint64_t start = 0u;
    uint32_t visited = 0u;
    uint32_t extent = locate(offset, start, visited);
    offset -= start;
    size_t done = 0u;
    for (;; extent++) {
        const uint64_t available = lengths_[extent] - offset;
        const size_t   chunk = available < count - done ? static_cast<size_t>(available) : count - done;
        if (chunk != 0u) copy(static_cast<uint8_t *>(pointers_[extent]) + offset, done, chunk);
        done += chunk;
        offset = 0u;
        if (done == count) break;
    }
    remember(extent);
}

}

#endif
