#ifndef AV_MAPPED_ROWS_HPP
#define AV_MAPPED_ROWS_HPP

#include <stdint.h>

namespace av {

class MappedRows {
public:
    virtual void open(const uint8_t *mapping) = 0;
    virtual void copy(uint8_t *to, uint64_t offset, uint64_t size) const = 0;

protected:
    ~MappedRows() = default;
};

}

#endif
