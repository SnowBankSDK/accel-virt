#ifndef AV_COPIED_ROWS_HPP
#define AV_COPIED_ROWS_HPP

#include "executor/d3d/mapped_rows.hpp"

namespace av {

class CopiedRows final : public MappedRows {
public:
    CopiedRows();

    void open(const uint8_t *mapping) override;
    void copy(uint8_t *to, uint64_t offset, uint64_t size) const override;

private:
    const uint8_t *mapping_;
};

}

#endif
