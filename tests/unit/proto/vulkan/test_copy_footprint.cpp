#include "proto/vulkan/copy_footprint.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::CopyFootprint;

namespace {

constexpr av::vkproto::FormatLayout rgba8 = {4u, 1u, 1u};
constexpr av::vkproto::FormatLayout bc1 = {8u, 4u, 4u};

}

TEST(copy_footprint, tight_rows_span_whole_texel_blocks_one_after_another)
{ std::uint64_t bytes = 0u;
  CHECK(CopyFootprint(rgba8).bytes(1u, {64u, 64u, 1u}, 0u, 0u, bytes));
  CHECK_EQ(bytes, 16384u);
  CHECK(CopyFootprint(bc1).bytes(1u, {64u, 64u, 1u}, 0u, 0u, bytes));
  CHECK_EQ(bytes, 2048u);
  CHECK(CopyFootprint(bc1).bytes(1u, {1u, 1u, 1u}, 0u, 0u, bytes));
  CHECK_EQ(bytes, 8u); }

TEST(copy_footprint, a_longer_row_or_image_spreads_the_rows_but_the_last_row_ends_at_its_texels)
{ std::uint64_t bytes = 0u;
  CHECK(CopyFootprint(rgba8).bytes(1u, {64u, 64u, 1u}, 128u, 0u, bytes));
  CHECK_EQ(bytes, (63u * 128u + 64u) * 4u);
  CHECK(CopyFootprint(rgba8).bytes(2u, {64u, 64u, 1u}, 0u, 0u, bytes));
  CHECK_EQ(bytes, 2u * 16384u);
  CHECK(CopyFootprint(bc1).bytes(2u, {64u, 64u, 1u}, 0u, 128u, bytes));
  CHECK_EQ(bytes, 4096u + 15u * 128u + 128u);
  CHECK(CopyFootprint(rgba8).bytes(1u, {4u, 4u, 3u}, 0u, 0u, bytes));
  CHECK_EQ(bytes, 3u * 64u); }

TEST(copy_footprint, a_row_shorter_than_the_extent_an_empty_extent_or_an_unsized_block_has_no_footprint)
{ std::uint64_t bytes = 7u;
  CHECK(!CopyFootprint(rgba8).bytes(1u, {64u, 64u, 1u}, 32u, 0u, bytes));
  CHECK_EQ(bytes, 0u);
  CHECK(!CopyFootprint(rgba8).bytes(1u, {64u, 64u, 1u}, 0u, 32u, bytes));
  CHECK(!CopyFootprint(rgba8).bytes(1u, {0u, 64u, 1u}, 0u, 0u, bytes));
  CHECK(!CopyFootprint(rgba8).bytes(0u, {64u, 64u, 1u}, 0u, 0u, bytes));
  CHECK(!CopyFootprint(av::vkproto::FormatLayout{0u, 1u, 1u}).bytes(1u, {1u, 1u, 1u}, 0u, 0u, bytes)); }

TEST(copy_footprint, a_footprint_too_large_to_count_is_refused)
{ std::uint64_t bytes = 0u;
  CHECK(!CopyFootprint(rgba8).bytes(0xFFFFFFFFu, {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu}, 0u, 0u, bytes));
  CHECK(!CopyFootprint(rgba8).bytes(std::uint64_t{1} << 40, {1u, 2u, 0xFFFFFFFFu}, 0u, 0u, bytes)); }
