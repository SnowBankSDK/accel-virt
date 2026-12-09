#include "core/support/status.hpp"
#include "proto/escape/vblank_count_record.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size);

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    av::VblankCountRecord record;
    const bool asked = record.decode(data, size) == av::Status::ok;
    if (asked && (record.newest() != 0u || record.reported() != 0u || record.armed() != 0u)) __builtin_trap();
    if (!asked && record.read_answer(data, size) != av::Status::ok) return 0;
    std::uint8_t again[av::VblankCountRecord::encoded_size] = {};
    if (record.encode(again, sizeof again) != av::Status::ok) __builtin_trap();
    if (std::memcmp(again, data, sizeof again) != 0) __builtin_trap();
    return 0;
}
