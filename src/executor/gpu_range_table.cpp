#include "executor/gpu_range_table.hpp"

#include "core/trace/function_scope.hpp"

#include <string.h>

namespace av {

GpuRangeTable::GpuRangeTable(uint32_t rows) : rows_(rows)
{
    AV_SCOPE("GpuRangeTable::GpuRangeTable");
}

uint64_t GpuRangeTable::bytes() const
{
    AV_SCOPE("GpuRangeTable::bytes");
    return header_bytes + uint64_t{rows_} * sizeof(Row);
}

bool GpuRangeTable::fill(void *out, uint64_t capacity, const Row *rows) const
{
    AV_SCOPE("GpuRangeTable::fill");
    if (out == nullptr || (rows_ != 0u && rows == nullptr) || capacity < bytes()) return false;
    for (uint32_t index = 0u; index < rows_; index++) {
        if (rows[index].bytes_ == 0u || rows[index].guest_ + rows[index].bytes_ < rows[index].guest_) return false;
        if (index != 0u && rows[index].guest_ - rows[index - 1u].guest_ < rows[index - 1u].bytes_) return false;
        if (index != 0u && rows[index].guest_ < rows[index - 1u].guest_) return false;
    }
    uint8_t *const bytes = static_cast<uint8_t *>(out);
    const uint32_t header[2] = {rows_, 0u};
    memcpy(bytes, header, sizeof header);
    if (rows_ != 0u && static_cast<const void *>(bytes + header_bytes) != static_cast<const void *>(rows))
        memcpy(bytes + header_bytes, rows, uint64_t{rows_} * sizeof(Row));
    return true;
}

bool GpuRangeTable::lookup(const void *table, uint64_t guest, uint64_t &host, uint64_t &room) const
{
    AV_SCOPE("GpuRangeTable::lookup");
    host = 0u;
    room = 0u;
    if (table == nullptr) return false;
    const uint8_t *const bytes = static_cast<const uint8_t *>(table);
    uint32_t low = 0u, high = rows_;
    Row      row = {};
    while (low < high) {
        const uint32_t mid = (low + high) / 2u;
        memcpy(&row, bytes + header_bytes + uint64_t{mid} * sizeof(Row), sizeof row);
        if (row.guest_ <= guest) low = mid + 1u;
        else high = mid;
    }
    if (low == 0u) return false;
    memcpy(&row, bytes + header_bytes + uint64_t{low - 1u} * sizeof(Row), sizeof row);
    const uint64_t into = guest - row.guest_;
    if (into >= row.bytes_) return false;
    host = row.host_ + into;
    room = row.bytes_ - into;
    return true;
}

}
