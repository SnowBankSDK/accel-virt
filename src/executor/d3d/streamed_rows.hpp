#ifndef AV_STREAMED_ROWS_HPP
#define AV_STREAMED_ROWS_HPP

#include "executor/d3d/mapped_rows.hpp"

#if defined(__x86_64__)
namespace av {

class StreamedRows final : public MappedRows {
public:
    StreamedRows();

    void open(const uint8_t *mapping) override;
    void copy(uint8_t *to, uint64_t offset, uint64_t size) const override;

private:
    const uint8_t *mapping_;
};

}
#endif

#endif
