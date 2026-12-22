#include "core/support/status.hpp"
#include "proto/renderer/copy_surface_message.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size);

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    if (size == 0u) return 0;
    av::CopySurfaceMessage message;
    if (message.decode(data + 1u, size - 1u, data[0]) != av::Status::ok) return 0;
    static std::uint8_t again[av::CopySurfaceMessage::max_length];
    if (message.encoded_length() != size - 1u || message.encode(again, sizeof again) != av::Status::ok)
        __builtin_trap();
    if (std::memcmp(again, data + 1u, size - 1u) != 0) __builtin_trap();
    if (!message.surfaces().names() || message.count() == 0u) __builtin_trap();
    return 0;
}
