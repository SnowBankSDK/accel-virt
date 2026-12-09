#include "executor/gpu_range_table.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstring>
#include <vector>

using av::GpuRangeTable;

TEST(gpu_range_table_fill, lays_out_the_count_and_then_the_rows_the_patch_shader_reads)
{ const GpuRangeTable table(2u);
  const GpuRangeTable::Row rows[2] = {{0x1000u, 0x100u, 0xA000u}, {0x4000u, 0x200u, 0xB000u}};
  std::vector<std::uint8_t> bytes(table.bytes(), 0xEEu);
  CHECK(table.fill(bytes.data(), bytes.size(), rows));
  std::uint32_t header[2] = {};
  std::uint64_t first_guest = 0u, second_host = 0u;
  std::memcpy(header, bytes.data(), sizeof header);
  std::memcpy(&first_guest, bytes.data() + 8u, sizeof first_guest);
  std::memcpy(&second_host, bytes.data() + 8u + 24u + 16u, sizeof second_host);
  CHECK_EQ(header[0], 2u);
  CHECK_EQ(header[1], 0u);
  CHECK(first_guest == 0x1000u);
  CHECK(second_host == 0xB000u);
  CHECK(bytes.size() == 8u + 2u * 24u); }

TEST(gpu_range_table_fill, refuses_a_short_buffer_unsorted_overlapping_or_empty_rows)
{ std::vector<std::uint8_t> bytes(256u);
  const GpuRangeTable::Row ok[1] = {{0x1000u, 0x100u, 0xA000u}};
  CHECK(!GpuRangeTable(1u).fill(bytes.data(), 8u + 23u, ok));
  CHECK(GpuRangeTable(1u).fill(bytes.data(), 8u + 24u, ok));
  CHECK(!GpuRangeTable(1u).fill(nullptr, bytes.size(), ok));
  CHECK(!GpuRangeTable(1u).fill(bytes.data(), bytes.size(), nullptr));
  const GpuRangeTable::Row overlapping[2] = {{0x1000u, 0x100u, 1u}, {0x1080u, 0x100u, 2u}};
  CHECK(!GpuRangeTable(2u).fill(bytes.data(), bytes.size(), overlapping));
  const GpuRangeTable::Row unsorted[2] = {{0x2000u, 0x10u, 1u}, {0x1000u, 0x10u, 2u}};
  CHECK(!GpuRangeTable(2u).fill(bytes.data(), bytes.size(), unsorted));
  const GpuRangeTable::Row empty[1] = {{0x1000u, 0u, 1u}};
  CHECK(!GpuRangeTable(1u).fill(bytes.data(), bytes.size(), empty));
  const GpuRangeTable::Row wrapping[1] = {{~std::uint64_t{0} - 0xFu, 0x20u, 1u}};
  CHECK(!GpuRangeTable(1u).fill(bytes.data(), bytes.size(), wrapping));
  CHECK(GpuRangeTable(0u).fill(bytes.data(), bytes.size(), nullptr)); }

TEST(gpu_range_table_lookup, maps_inside_a_row_and_answers_no_address_and_no_room_outside_every_row)
{ const GpuRangeTable table(2u);
  const GpuRangeTable::Row rows[2] = {{0x1000u, 0x100u, 0xA000u}, {0x4000u, 0x200u, 0xB000u}};
  std::vector<std::uint8_t> bytes(table.bytes());
  CHECK(table.fill(bytes.data(), bytes.size(), rows));
  std::uint64_t host = 0u, room = 0u;
  CHECK(table.lookup(bytes.data(), 0x1010u, host, room));
  CHECK(host == 0xA010u);
  CHECK(room == 0xF0u);
  CHECK(table.lookup(bytes.data(), 0x41FFu, host, room));
  CHECK(host == 0xB1FFu);
  CHECK(room == 1u);
  CHECK(!table.lookup(bytes.data(), 0x1100u, host, room));
  CHECK(host == 0u);
  CHECK(room == 0u);
  CHECK(!table.lookup(bytes.data(), 0x0FFFu, host, room));
  CHECK(!table.lookup(bytes.data(), 0x4200u, host, room));
  CHECK(!table.lookup(bytes.data(), ~std::uint64_t{0}, host, room));
  CHECK(!table.lookup(nullptr, 0x1010u, host, room)); }
