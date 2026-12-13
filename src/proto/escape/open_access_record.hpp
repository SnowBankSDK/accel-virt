#ifndef AV_OPEN_ACCESS_RECORD_HPP
#define AV_OPEN_ACCESS_RECORD_HPP

#include "core/support/status.hpp"

#include <stddef.h>
#include <stdint.h>

namespace av {

// A user-mode driver asks how Windows opened an allocation it was just handed: Windows tells the miniport
// whether an open is read-only, and the user-mode driver nothing.
class OpenAccessRecord {
public:
    static constexpr size_t   encoded_size = 16u;
    static constexpr uint32_t magic = 0x004F5641u;

    OpenAccessRecord();
    explicit OpenAccessRecord(uint32_t allocation);

    uint32_t         allocation() const;
    bool             read_only() const;
    OpenAccessRecord answered(bool read_only) const;

    [[nodiscard]] Status encode(uint8_t *bytes, size_t capacity) const;
    [[nodiscard]] Status decode(const uint8_t *bytes, size_t length);

private:
    uint32_t allocation_;
    uint32_t read_only_;
};

}

#endif
