#ifndef AV_VBLANK_COUNT_RECORD_HPP
#define AV_VBLANK_COUNT_RECORD_HPP

#include "core/support/status.hpp"

#include <stddef.h>
#include <stdint.h>

namespace av {

class VblankRecord;

class VblankCountRecord {
public:
    static constexpr size_t   encoded_size = 48u;
    static constexpr uint32_t magic = 0x00475641u;

    VblankCountRecord();

    uint64_t          newest() const;
    uint64_t          newest_ns() const;
    uint64_t          reported() const;
    uint64_t          reported_ns() const;
    uint64_t          armed() const;
    VblankCountRecord answered(const VblankRecord &newest, const VblankRecord &reported, uint64_t armed) const;

    [[nodiscard]] Status encode(uint8_t *bytes, size_t capacity) const;
    [[nodiscard]] Status decode(const uint8_t *bytes, size_t length);
    [[nodiscard]] Status read_answer(const uint8_t *bytes, size_t length);

private:
    static constexpr uint16_t version = 1u;

    [[nodiscard]] Status read(const uint8_t *bytes, size_t length, bool answered);

    uint64_t newest_;
    uint64_t newest_ns_;
    uint64_t reported_;
    uint64_t reported_ns_;
    uint64_t armed_;
};

}

#endif
