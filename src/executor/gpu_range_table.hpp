#ifndef AV_GPU_RANGE_TABLE_HPP
#define AV_GPU_RANGE_TABLE_HPP

#include <stdint.h>

namespace av {

// The table vkd3d-proton's ExecuteIndirect and acceleration structure passes look application addresses up
// in: a count, then rows sorted by guest address. An address outside every row is the runtime's to bind as a
// null view of its kind, so the table carries no address for it.
class GpuRangeTable {
public:
    struct Row {
        uint64_t guest_;
        uint64_t bytes_;
        uint64_t host_;
    };

    static constexpr uint64_t header_bytes = 8u;

    explicit GpuRangeTable(uint32_t rows);

    uint64_t bytes() const;
    [[nodiscard]] bool fill(void *out, uint64_t capacity, const Row *rows) const;
    bool lookup(const void *table, uint64_t guest, uint64_t &host, uint64_t &room) const;

private:
    uint32_t rows_;
};

}

#endif
