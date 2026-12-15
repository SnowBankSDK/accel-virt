#include "executor/d3d/narrowed_rows.hpp"
#include "executor/d3d/widened_rows.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstring>
#include <initializer_list>

using av::NarrowedRows;
using av::WidenedRows;

namespace {

constexpr std::uint32_t told_texel = 12u, stored_texel = 16u;

// Two slices of three rows of five stored texels, each row followed by padding the mapping's pitch leaves.
struct Stored {
    static constexpr std::uint32_t width = 5u, rows = 3u, slices = 2u, row_pitch = 96u, depth_pitch = 320u;
    std::uint8_t bytes[depth_pitch * slices];
    std::uint8_t told[width * told_texel * rows * slices];

    Stored()
    {
        std::memset(bytes, 0xEE, sizeof bytes);
        std::uint32_t at = 0u;
        for (std::uint32_t slice = 0u; slice < slices; slice++)
            for (std::uint32_t row = 0u; row < rows; row++)
                for (std::uint32_t texel = 0u; texel < width; texel++)
                    for (std::uint32_t byte = 0u; byte < told_texel; byte++) {
                        const std::uint8_t value = static_cast<std::uint8_t>(at * 7u + 3u);
                        bytes[slice * depth_pitch + row * row_pitch + texel * stored_texel + byte] = value;
                        told[at++] = value;
                    }
    }
};

}

TEST(narrowed_rows, the_three_channels_of_every_stored_texel_are_read_in_order_and_the_fourth_is_left_out)
{
    const Stored stored;
    NarrowedRows rows(Stored::width * told_texel, Stored::width * told_texel * Stored::rows, Stored::row_pitch,
                      Stored::depth_pitch);
    rows.open(stored.bytes);
    std::uint8_t read[sizeof stored.told + 2u];
    std::memset(read, 0x55, sizeof read);
    rows.copy(read + 1u, 0u, sizeof stored.told);
    CHECK(std::memcmp(read + 1u, stored.told, sizeof stored.told) == 0);
    CHECK_EQ(read[0], 0x55u);
    CHECK_EQ(read[sizeof read - 1u], 0x55u);
}

TEST(narrowed_rows, a_read_may_start_and_end_inside_a_texel_a_row_and_a_slice)
{
    const Stored stored;
    NarrowedRows rows(Stored::width * told_texel, Stored::width * told_texel * Stored::rows, Stored::row_pitch,
                      Stored::depth_pitch);
    rows.open(stored.bytes);
    for (std::uint32_t start : {0u, 1u, 11u, 12u, 59u, 60u, 61u, 179u, 180u, 185u})
        for (std::uint32_t size : {0u, 1u, 5u, 12u, 13u, 60u, 170u}) {
            if (start + size > sizeof stored.told) continue;
            std::uint8_t read[sizeof stored.told + 2u];
            std::memset(read, 0x55, sizeof read);
            rows.copy(read + 1u, start, size);
            CHECK(std::memcmp(read + 1u, stored.told + start, size) == 0);
            CHECK_EQ(read[0], 0x55u);
            CHECK_EQ(read[1u + size], 0x55u);
        }
}

TEST(narrowed_rows, rows_with_no_mapping_or_no_shape_read_nothing)
{
    const Stored stored;
    std::uint8_t read[4] = {0x55u, 0x55u, 0x55u, 0x55u};
    NarrowedRows unopened(60u, 180u, Stored::row_pitch, Stored::depth_pitch);
    unopened.copy(read, 0u, sizeof read);
    NarrowedRows no_row(0u, 180u, Stored::row_pitch, Stored::depth_pitch);
    no_row.open(stored.bytes);
    no_row.copy(read, 0u, sizeof read);
    NarrowedRows no_slice(60u, 0u, Stored::row_pitch, Stored::depth_pitch);
    no_slice.open(stored.bytes);
    no_slice.copy(read, 0u, sizeof read);
    for (std::uint8_t byte : read) CHECK_EQ(byte, 0x55u);
}
