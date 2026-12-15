#include "executor/d3d/widened_rows.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstring>

using av::WidenedRows;

namespace {

constexpr std::uint32_t told_texel = 12u, stored_texel = 16u, fourth = 0x3f800000u;

struct Rows {
    WidenedRows  widened;
    std::uint8_t told[3u * 40u];

    Rows()
    {
        for (std::uint32_t at = 0u; at < sizeof told; at++) told[at] = static_cast<std::uint8_t>(at * 5u + 1u);
    }
};

}

TEST(widened_rows, every_texel_keeps_its_three_channels_and_gains_the_fourth_word_and_row_padding_is_skipped)
{
    static Rows rows;
    // Three rows of three texels, each row 40 bytes apart.
    const std::uint8_t *const filled = rows.widened.fill(rows.told, 40u, 3u, 3u, fourth);
    CHECK(filled != nullptr);
    if (filled == nullptr) return;
    for (std::uint32_t row = 0u; row < 3u; row++)
        for (std::uint32_t texel = 0u; texel < 3u; texel++) {
            const std::uint8_t *const stored = filled + (row * 3u + texel) * stored_texel;
            CHECK(std::memcmp(stored, rows.told + row * 40u + texel * told_texel, told_texel) == 0);
            CHECK(std::memcmp(stored + told_texel, &fourth, sizeof fourth) == 0);
        }
    CHECK_EQ(rows.widened.row_bytes(3u), 3u * stored_texel);
}

TEST(widened_rows, a_piece_holds_most_texels_and_no_more)
{
    static Rows rows;
    static std::uint8_t wide[WidenedRows::most_texels * told_texel + told_texel];
    CHECK(rows.widened.fill(wide, WidenedRows::most_texels * told_texel, WidenedRows::most_texels, 1u, 1u) != nullptr);
    CHECK(rows.widened.fill(wide, 12u, 1u, WidenedRows::most_texels, 1u) != nullptr);
    CHECK(rows.widened.fill(wide, WidenedRows::most_texels * told_texel, WidenedRows::most_texels + 1u, 1u, 1u) == nullptr);
    CHECK(rows.widened.fill(wide, 12u, 2u, WidenedRows::most_texels / 2u + 1u, 1u) == nullptr);
    CHECK_EQ(rows.widened.row_bytes(WidenedRows::most_texels), WidenedRows::most_texels * stored_texel);
    CHECK_EQ(rows.widened.row_bytes(WidenedRows::most_texels + 1u), 0u);
}

TEST(widened_rows, no_rows_and_no_source_fill_nothing)
{
    static Rows rows;
    CHECK(rows.widened.fill(nullptr, 12u, 1u, 1u, 1u) == nullptr);
    CHECK(rows.widened.fill(rows.told, 12u, 0u, 1u, 1u) == nullptr);
}
