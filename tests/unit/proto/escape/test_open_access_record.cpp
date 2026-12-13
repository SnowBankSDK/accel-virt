#include "core/support/status.hpp"
#include "harness/framework/byte_layout.hpp"
#include "harness/framework/guarded_buffer.hpp"
#include "harness/framework/hostile_sweep.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/escape/open_access_record.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

using av::ByteLayout;
using av::GuardedBuffer;
using av::OpenAccessRecord;
using av::Status;

namespace {

constexpr std::uint32_t allocation = 0x40000007u;

bool rejects(const std::uint8_t *bytes, std::size_t length)
{
    OpenAccessRecord record;
    const Status status = record.decode(bytes, length);
    if (status == Status::ok) {
        std::uint8_t again[OpenAccessRecord::encoded_size] = {};
        if (record.encode(again, sizeof again) != Status::ok || std::memcmp(again, bytes, sizeof again) != 0)
            av::TestRegistry::instance().record_failure(__FILE__, __LINE__, "accepted input did not round trip");
    }
    return status != Status::ok;
}

}

TEST(open_access_record_encode, is_the_magic_the_allocation_the_answer_and_a_zero_tail)
{ GuardedBuffer bytes(OpenAccessRecord::encoded_size);
  CHECK_STATUS(OpenAccessRecord(allocation).encode(bytes.data(), bytes.size()), Status::ok);
  const std::uint8_t question[16] = {'A', 'V', 'O', 0, 0x07u, 0x00u, 0x00u, 0x40u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
  CHECK(std::memcmp(bytes.data(), question, sizeof question) == 0);
  CHECK_STATUS(OpenAccessRecord(allocation).answered(true).encode(bytes.data(), bytes.size()), Status::ok);
  const ByteLayout layout(bytes.data(), bytes.size());
  CHECK(layout.at(0u, 4u) == OpenAccessRecord::magic);
  CHECK(layout.at(4u, 4u) == allocation);
  CHECK(layout.at(8u, 4u) == 1u);
  CHECK(layout.at(12u, 4u) == 0u);
  CHECK_EQ(OpenAccessRecord::encoded_size, 16u);
  CHECK(bytes.guards_intact()); }

TEST(open_access_record, round_trips_through_its_encoding)
{ std::uint8_t bytes[OpenAccessRecord::encoded_size] = {};
  CHECK_STATUS(OpenAccessRecord(0xFFFFFFFFu).encode(bytes, sizeof bytes), Status::ok);
  OpenAccessRecord decoded;
  CHECK_EQ(decoded.allocation(), 0u);
  CHECK(!decoded.read_only());
  CHECK_STATUS(decoded.decode(bytes, sizeof bytes), Status::ok);
  CHECK_EQ(decoded.allocation(), 0xFFFFFFFFu);
  CHECK(!decoded.read_only()); }

TEST(open_access_record_answered, keeps_the_allocation_and_says_how_it_was_opened)
{ const OpenAccessRecord asked(allocation);
  CHECK(!asked.read_only());
  const OpenAccessRecord read_only = asked.answered(true);
  CHECK(read_only.read_only());
  CHECK_EQ(read_only.allocation(), allocation);
  CHECK(!asked.read_only());
  const OpenAccessRecord writable = read_only.answered(false);
  CHECK(!writable.read_only());
  CHECK_EQ(writable.allocation(), allocation);
  std::uint8_t bytes[OpenAccessRecord::encoded_size] = {};
  CHECK_STATUS(read_only.encode(bytes, sizeof bytes), Status::ok);
  OpenAccessRecord decoded;
  CHECK_STATUS(decoded.decode(bytes, sizeof bytes), Status::ok);
  CHECK(decoded.read_only());
  CHECK_EQ(decoded.allocation(), allocation);
  CHECK_STATUS(writable.encode(bytes, sizeof bytes), Status::ok);
  CHECK_STATUS(decoded.decode(bytes, sizeof bytes), Status::ok);
  CHECK(!decoded.read_only()); }

TEST(open_access_record_encode, a_short_or_missing_destination_is_too_large)
{ GuardedBuffer buffer(OpenAccessRecord::encoded_size - 1u);
  CHECK_STATUS(OpenAccessRecord(allocation).encode(buffer.data(), buffer.size()), Status::too_large);
  CHECK(buffer.guards_intact());
  CHECK_STATUS(OpenAccessRecord(allocation).encode(buffer.data(), 0u), Status::too_large);
  CHECK(buffer.guards_intact());
  CHECK_STATUS(OpenAccessRecord(allocation).encode(nullptr, OpenAccessRecord::encoded_size), Status::too_large); }

TEST(open_access_record_encode, writes_no_further_than_its_size_into_a_longer_destination)
{ GuardedBuffer buffer(OpenAccessRecord::encoded_size + 8u);
  std::memset(buffer.data(), 0xA5, buffer.size());
  CHECK_STATUS(OpenAccessRecord(allocation).answered(true).encode(buffer.data(), buffer.size()), Status::ok);
  for (std::size_t at = OpenAccessRecord::encoded_size; at < buffer.size(); at++) CHECK_EQ(buffer.data()[at], 0xA5u);
  CHECK(buffer.guards_intact()); }

TEST(open_access_record_decode, every_field_is_judged_and_a_refused_record_keeps_what_it_had)
{ struct Case { const char *what; std::size_t at; std::uint8_t width; std::uint32_t value; };
  const Case cases[] = {
      {"another record's magic", 0u, 4u, 0x00475641u},
      {"no magic", 0u, 4u, 0u},
      {"no allocation", 4u, 4u, 0u},
      {"read_only 2", 8u, 4u, 2u},
      {"read_only with a high bit", 8u, 4u, 0x80000001u},
      {"read_only all ones", 8u, 4u, 0xFFFFFFFFu},
      {"tail, first byte", 12u, 1u, 1u},
      {"tail, last byte", 15u, 1u, 0x80u},
  };
  for (const Case &one : cases) {
      std::uint8_t bytes[OpenAccessRecord::encoded_size] = {};
      CHECK_STATUS(OpenAccessRecord(allocation).answered(true).encode(bytes, sizeof bytes), Status::ok);
      std::memcpy(bytes + one.at, &one.value, one.width);
      OpenAccessRecord decoded = OpenAccessRecord(9u).answered(true);
      CHECK_STATUS(decoded.decode(bytes, sizeof bytes), Status::malformed);
      CHECK_EQ(decoded.allocation(), 9u);
      CHECK(decoded.read_only());
  } }

TEST(open_access_record_decode, the_smallest_and_largest_values_it_admits_are_read)
{ std::uint8_t bytes[OpenAccessRecord::encoded_size] = {};
  CHECK_STATUS(OpenAccessRecord(1u).encode(bytes, sizeof bytes), Status::ok);
  OpenAccessRecord decoded;
  CHECK_STATUS(decoded.decode(bytes, sizeof bytes), Status::ok);
  CHECK_EQ(decoded.allocation(), 1u);
  CHECK(!decoded.read_only());
  CHECK_STATUS(OpenAccessRecord(0xFFFFFFFFu).answered(true).encode(bytes, sizeof bytes), Status::ok);
  CHECK_STATUS(decoded.decode(bytes, sizeof bytes), Status::ok);
  CHECK_EQ(decoded.allocation(), 0xFFFFFFFFu);
  CHECK(decoded.read_only()); }

TEST(open_access_record_decode, refuses_any_other_length_and_missing_bytes)
{ std::uint8_t bytes[OpenAccessRecord::encoded_size + 1u] = {};
  CHECK_STATUS(OpenAccessRecord(allocation).encode(bytes, sizeof bytes), Status::ok);
  OpenAccessRecord decoded = OpenAccessRecord(9u).answered(true);
  for (std::size_t length = 0u; length < OpenAccessRecord::encoded_size; length++)
      CHECK_STATUS(decoded.decode(bytes, length), Status::malformed);
  CHECK_STATUS(decoded.decode(bytes, OpenAccessRecord::encoded_size + 1u), Status::malformed);
  CHECK_STATUS(decoded.decode(bytes, ~std::size_t{0}), Status::malformed);
  CHECK_STATUS(decoded.decode(nullptr, OpenAccessRecord::encoded_size), Status::malformed);
  CHECK_STATUS(decoded.decode(nullptr, 0u), Status::malformed);
  CHECK_EQ(decoded.allocation(), 9u);
  CHECK(decoded.read_only());
  CHECK_STATUS(decoded.decode(bytes, OpenAccessRecord::encoded_size), Status::ok);
  CHECK_EQ(decoded.allocation(), allocation); }

TEST(open_access_record_decode, survives_the_hostile_sweep)
{ std::uint8_t bytes[OpenAccessRecord::encoded_size] = {};
  CHECK_STATUS(OpenAccessRecord(allocation).encode(bytes, sizeof bytes), Status::ok);
  const av::HostileSweep sweep(rejects, bytes, sizeof bytes);
  sweep.run();
  CHECK(sweep.cases_run() > 128u);
  const std::uint32_t the_record_itself = 1u;
  const std::uint32_t allocation_bits = 32u;
  const std::uint32_t read_only_bit = 1u;
  CHECK_EQ(sweep.rejections(), sweep.cases_run() - (the_record_itself + allocation_bits + read_only_bit)); }
