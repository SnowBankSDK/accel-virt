#include "harness/framework/test_registry.hpp"
#include "icd/d3d/map_intent.hpp"

#include <stdint.h>

using av::d3d::MapIntent;

namespace {
constexpr uint32_t map_read = 1u;
constexpr uint32_t map_write = 2u;
constexpr uint32_t map_read_write = 3u;
constexpr uint32_t map_write_discard = 4u;
constexpr uint32_t map_write_no_overwrite = 5u;
}

TEST(map_intent, a_write_map_starts_from_the_resource_s_contents_since_it_keeps_every_byte_it_does_not_write)
{ const MapIntent write(map_write);
  CHECK(write.reads_back());
  CHECK(write.writes());
  CHECK(!write.discards());
  CHECK_EQ(write.copy_flags(), 0u); }

TEST(map_intent, reads_start_from_the_resource_s_contents_and_only_a_read_writes_nothing)
{ const MapIntent read(map_read);
  CHECK(read.reads_back());
  CHECK(!read.writes());
  CHECK(!read.discards());
  const MapIntent read_write(map_read_write);
  CHECK(read_write.reads_back());
  CHECK(read_write.writes());
  CHECK_EQ(read_write.copy_flags(), 0u); }

TEST(map_intent, a_discard_or_no_overwrite_map_of_a_dynamic_resource_reads_nothing_back_and_says_so_to_the_copy)
{ const MapIntent discard(map_write_discard);
  CHECK(!discard.reads_back());
  CHECK(discard.writes());
  CHECK(discard.discards());
  CHECK_EQ(discard.copy_flags(), MapIntent::copy_discard);
  const MapIntent no_overwrite(map_write_no_overwrite);
  CHECK(!no_overwrite.reads_back());
  CHECK(no_overwrite.writes());
  CHECK(!no_overwrite.discards());
  CHECK_EQ(no_overwrite.copy_flags(), MapIntent::copy_no_overwrite); }

TEST(map_intent, a_type_outside_the_ddi_s_reads_nothing_back)
{ CHECK(!MapIntent(0u).reads_back());
  CHECK(!MapIntent(6u).reads_back());
  CHECK(!MapIntent(6u).discards());
  CHECK_EQ(MapIntent(6u).copy_flags(), 0u); }
