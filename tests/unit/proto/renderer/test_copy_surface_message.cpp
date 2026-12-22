#include "core/support/status.hpp"
#include "harness/framework/byte_layout.hpp"
#include "harness/framework/guarded_buffer.hpp"
#include "harness/framework/hostile_sweep.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/dma/present_region.hpp"
#include "proto/renderer/copy_surface_message.hpp"
#include "proto/resources/surface_pair.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

using av::ByteLayout;
using av::CopySurfaceMessage;
using av::GuardedBuffer;
using av::PresentRegion;
using av::Status;
using av::SurfacePair;

namespace {

constexpr std::size_t two_length = CopySurfaceMessage::fixed_size + 2u * PresentRegion::encoded_size;

CopySurfaceMessage sample()
{
    CopySurfaceMessage message(SurfacePair(0x1122334455667788ull, 0x99u));
    CHECK_STATUS(message.append(PresentRegion(1u, 2u, 3u, 4u, 5u, 6u)), Status::ok);
    CHECK_STATUS(message.append(PresentRegion(0u, 0u, 7u, 0u, 640u, 480u)), Status::ok);
    return message;
}

void put(std::uint8_t *bytes, std::size_t offset, std::size_t width, std::uint64_t value)
{
    for (std::size_t i = 0u; i < width; i++) bytes[offset + i] = static_cast<std::uint8_t>(value >> (8u * i));
}

bool rejects(const std::uint8_t *bytes, std::size_t length)
{
    CopySurfaceMessage message;
    const Status       status = message.decode(bytes, length, CopySurfaceMessage::descriptors);
    if (status == Status::ok) {
        std::uint8_t again[two_length] = {};
        if (message.encoded_length() != length || message.encode(again, sizeof again) != Status::ok ||
            std::memcmp(again, bytes, length) != 0)
            av::TestRegistry::instance().record_failure(__FILE__, __LINE__, "accepted input did not round trip");
    }
    return status != Status::ok;
}

}

TEST(copy_surface_message_encode, is_the_two_keys_the_count_a_zero_then_each_region)
{ GuardedBuffer bytes(two_length);
  CHECK_EQ(sample().encoded_length(), two_length);
  CHECK_STATUS(sample().encode(bytes.data(), bytes.size()), Status::ok);
  const ByteLayout layout(bytes.data(), bytes.size());
  CHECK(layout.at(0u, 8u) == 0x1122334455667788ull);
  CHECK(layout.at(8u, 8u) == 0x99u);
  CHECK(layout.at(16u, 4u) == 2u);
  CHECK(layout.at(20u, 4u) == 0u);
  CHECK(layout.at(24u, 4u) == 1u);
  CHECK(layout.at(44u, 4u) == 6u);
  CHECK(layout.at(56u, 4u) == 7u);
  CHECK(layout.at(68u, 4u) == 480u);
  CHECK_EQ(CopySurfaceMessage::descriptors, 0u);
  CHECK(bytes.guards_intact()); }

TEST(copy_surface_message, round_trips_the_most_regions_a_present_carries_and_holds_no_more)
{ static std::uint8_t bytes[CopySurfaceMessage::max_length];
  CopySurfaceMessage  message(SurfacePair(9u, 10u));
  for (std::uint32_t index = 0u; index < CopySurfaceMessage::max_regions; index++)
      CHECK_STATUS(message.append(PresentRegion(index, 0u, 0u, index, 1u, 2u)), Status::ok);
  CHECK_STATUS(message.append(PresentRegion(0u, 0u, 0u, 0u, 1u, 1u)), Status::no_space);
  CHECK_EQ(message.count(), CopySurfaceMessage::max_regions);
  CHECK_EQ(message.encoded_length(), sizeof bytes);
  CHECK_STATUS(message.encode(bytes, sizeof bytes), Status::ok);
  CopySurfaceMessage decoded;
  CHECK_EQ(decoded.count(), 0u);
  CHECK_STATUS(decoded.decode(bytes, sizeof bytes, 0u), Status::ok);
  CHECK(decoded.surfaces() == SurfacePair(9u, 10u));
  CHECK_EQ(decoded.count(), CopySurfaceMessage::max_regions);
  CHECK_EQ(decoded.regions()[CopySurfaceMessage::max_regions - 1u].source_x(), CopySurfaceMessage::max_regions - 1u);
  CHECK_EQ(decoded.regions()[CopySurfaceMessage::max_regions - 1u].height(), 2u); }

TEST(copy_surface_message_append, refuses_an_empty_region)
{ CopySurfaceMessage message(SurfacePair(9u, 10u));
  CHECK_STATUS(message.append(PresentRegion(0u, 0u, 0u, 0u, 0u, 1u)), Status::invalid_parameter);
  CHECK_STATUS(message.append(PresentRegion(0u, 0u, 0u, 0u, 1u, 0u)), Status::invalid_parameter);
  CHECK_EQ(message.count(), 0u); }

TEST(copy_surface_message_encode, refuses_what_decode_would_and_a_short_or_missing_destination)
{ std::uint8_t bytes[two_length] = {};
  CHECK_STATUS(CopySurfaceMessage(SurfacePair(9u, 10u)).encode(bytes, sizeof bytes), Status::invalid_parameter);
  CopySurfaceMessage no_source(SurfacePair(0u, 10u));
  CHECK_STATUS(no_source.append(PresentRegion(0u, 0u, 0u, 0u, 1u, 1u)), Status::ok);
  CHECK_STATUS(no_source.encode(bytes, sizeof bytes), Status::invalid_parameter);
  CopySurfaceMessage no_destination(SurfacePair(9u, 0u));
  CHECK_STATUS(no_destination.append(PresentRegion(0u, 0u, 0u, 0u, 1u, 1u)), Status::ok);
  CHECK_STATUS(no_destination.encode(bytes, sizeof bytes), Status::invalid_parameter);
  GuardedBuffer buffer(two_length - 1u);
  CHECK_STATUS(sample().encode(buffer.data(), buffer.size()), Status::too_large);
  CHECK(buffer.guards_intact());
  CHECK_STATUS(sample().encode(nullptr, two_length), Status::too_large); }

TEST(copy_surface_message_decode, refuses_bad_fields_and_stays_unchanged)
{ struct Case { std::size_t offset; std::size_t width; std::uint64_t value; };
  const Case cases[] = {
      {0u, 8u, 0u},
      {8u, 8u, 0u},
      {16u, 4u, 0u},
      {16u, 4u, 1u},
      {16u, 4u, 3u},
      {16u, 4u, 0xFFFFFFFFu},
      {20u, 4u, 1u},
      {40u, 4u, 0u},
      {68u, 4u, 0u},
  };
  for (const Case &c : cases) {
      std::uint8_t bytes[two_length] = {};
      CHECK_STATUS(sample().encode(bytes, sizeof bytes), Status::ok);
      put(bytes, c.offset, c.width, c.value);
      CopySurfaceMessage decoded(SurfacePair(7u, 8u));
      CHECK_STATUS(decoded.decode(bytes, sizeof bytes, 0u), Status::malformed);
      CHECK(decoded.surfaces() == SurfacePair(7u, 8u));
      CHECK_EQ(decoded.count(), 0u);
  } }

TEST(copy_surface_message_decode, any_descriptor_or_a_length_other_than_the_count_gives_is_malformed)
{ std::uint8_t bytes[two_length + 1u] = {};
  CHECK_STATUS(sample().encode(bytes, sizeof bytes), Status::ok);
  CopySurfaceMessage decoded;
  CHECK_STATUS(decoded.decode(bytes, two_length, 1u), Status::malformed);
  CHECK_STATUS(decoded.decode(bytes, two_length - 1u, 0u), Status::malformed);
  CHECK_STATUS(decoded.decode(bytes, two_length + 1u, 0u), Status::malformed);
  CHECK_STATUS(decoded.decode(bytes, CopySurfaceMessage::fixed_size - 1u, 0u), Status::malformed);
  CHECK_STATUS(decoded.decode(nullptr, two_length, 0u), Status::malformed);
  CHECK_EQ(decoded.count(), 0u); }

TEST(copy_surface_message_decode, a_count_past_the_most_regions_is_malformed_even_when_they_arrived)
{ static std::uint8_t bytes[CopySurfaceMessage::max_length + PresentRegion::encoded_size];
  std::memset(bytes, 1, sizeof bytes);
  put(bytes, 16u, 4u, CopySurfaceMessage::max_regions + 1u);
  put(bytes, 20u, 4u, 0u);
  CopySurfaceMessage decoded;
  CHECK_STATUS(decoded.decode(bytes, sizeof bytes, 0u), Status::malformed); }

TEST(copy_surface_message_decode, survives_the_hostile_sweep)
{ std::uint8_t bytes[two_length] = {};
  CHECK_STATUS(sample().encode(bytes, sizeof bytes), Status::ok);
  const av::HostileSweep sweep(rejects, bytes, sizeof bytes);
  sweep.run();
  CHECK(sweep.rejections() > two_length); }
