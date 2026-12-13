#include "core/support/status.hpp"
#include "proto/escape/open_access_record.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size);

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    av::OpenAccessRecord record;
    if (record.decode(data, size) != av::Status::ok) {
        if (record.allocation() != 0u || record.read_only()) __builtin_trap();
        return 0;
    }
    if (size != av::OpenAccessRecord::encoded_size || record.allocation() == 0u) __builtin_trap();
    std::uint8_t again[av::OpenAccessRecord::encoded_size] = {};
    if (record.encode(again, sizeof again) != av::Status::ok) __builtin_trap();
    if (std::memcmp(again, data, sizeof again) != 0) __builtin_trap();
    const av::OpenAccessRecord answer = record.answered(!record.read_only());
    if (answer.allocation() != record.allocation() || answer.read_only() == record.read_only()) __builtin_trap();
    return 0;
}
