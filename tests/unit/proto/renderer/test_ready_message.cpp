#include "core/support/status.hpp"
#include "harness/framework/byte_layout.hpp"
#include "harness/framework/guarded_buffer.hpp"
#include "harness/framework/hostile_sweep.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/context/sub_api.hpp"
#include "proto/renderer/ready_message.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

using av::ByteLayout;
using av::GuardedBuffer;
using av::ReadyMessage;
using av::Status;
using av::SubApi;

namespace {
constexpr std::uint32_t offered = static_cast<std::uint32_t>(SubApi::vulkan) | static_cast<std::uint32_t>(SubApi::opencl);

bool rejects(const std::uint8_t *bytes, std::size_t length)
{
    ReadyMessage message;
    const Status status = message.decode(bytes, length, ReadyMessage::descriptors);
    if (status == Status::ok) {
        std::uint8_t again[ReadyMessage::encoded_size] = {};
        if (message.encode(again, sizeof again) != Status::ok || std::memcmp(again, bytes, sizeof again) != 0)
            av::TestRegistry::instance().record_failure(__FILE__, __LINE__, "accepted input did not round trip");
    }
    return status != Status::ok;
}

}

TEST(ready_message_encode, is_the_versions_the_sub_apis_and_whether_the_domain_shares_memory)
{ GuardedBuffer bytes(ReadyMessage::encoded_size);
  CHECK_STATUS(ReadyMessage(0x00010002u, 5u, 0xFFu, true).encode(bytes.data(), bytes.size()), Status::ok);
  const ByteLayout layout(bytes.data(), bytes.size());
  CHECK(layout.at(0u, 4u) == 0x00010002u);
  CHECK(layout.at(4u, 4u) == 5u);
  CHECK(layout.at(8u, 4u) == 0xFFu);
  CHECK(layout.at(12u, 4u) == 1u);
  CHECK_STATUS(ReadyMessage(0x00010002u, 5u, 0xFFu, false).encode(bytes.data(), bytes.size()), Status::ok);
  CHECK(layout.at(12u, 4u) == 0u);
  CHECK_EQ(ReadyMessage::encoded_size, 16u);
  CHECK_EQ(ReadyMessage::descriptors, 0u);
  CHECK(bytes.guards_intact()); }

TEST(ready_message, round_trips_through_its_encoding)
{ std::uint8_t bytes[ReadyMessage::encoded_size] = {};
  CHECK_STATUS(ReadyMessage(2u, 9u, offered, true).encode(bytes, sizeof bytes), Status::ok);
  ReadyMessage decoded;
  CHECK_EQ(decoded.version(), 0u);
  CHECK_EQ(decoded.sub_apis(), 0u);
  CHECK(!decoded.shares_memory());
  CHECK_STATUS(decoded.decode(bytes, sizeof bytes, 0u), Status::ok);
  CHECK_EQ(decoded.version(), 2u);
  CHECK_EQ(decoded.executor_abi(), 9u);
  CHECK_EQ(decoded.sub_apis(), offered);
  CHECK(decoded.shares_memory());
  CHECK_STATUS(ReadyMessage(2u, 9u, offered, false).encode(bytes, sizeof bytes), Status::ok);
  CHECK_STATUS(decoded.decode(bytes, sizeof bytes, 0u), Status::ok);
  CHECK(!decoded.shares_memory()); }

TEST(ready_message, a_renderer_offering_nothing_is_a_message)
{ std::uint8_t bytes[ReadyMessage::encoded_size] = {};
  CHECK_STATUS(ReadyMessage(1u, 1u, 0u, false).encode(bytes, sizeof bytes), Status::ok);
  ReadyMessage decoded(7u, 7u, offered, true);
  CHECK_STATUS(decoded.decode(bytes, sizeof bytes, 0u), Status::ok);
  CHECK_EQ(decoded.sub_apis(), 0u); }

TEST(ready_message_encode, refuses_a_sub_api_past_the_last_lane)
{ std::uint8_t bytes[ReadyMessage::encoded_size] = {};
  CHECK_STATUS(ReadyMessage(1u, 1u, 1u << (ReadyMessage::lanes - 1u), true).encode(bytes, sizeof bytes), Status::ok);
  CHECK_STATUS(ReadyMessage(1u, 1u, offered | (1u << ReadyMessage::lanes), true).encode(bytes, sizeof bytes),
               Status::invalid_parameter);
  CHECK_STATUS(ReadyMessage(1u, 1u, 0x80000000u, true).encode(bytes, sizeof bytes), Status::invalid_parameter); }

TEST(ready_message_encode, a_short_or_missing_destination_is_too_large)
{ GuardedBuffer buffer(ReadyMessage::encoded_size - 1u);
  CHECK_STATUS(ReadyMessage(1u, 1u, offered, true).encode(buffer.data(), buffer.size()), Status::too_large);
  CHECK(buffer.guards_intact());
  CHECK_STATUS(ReadyMessage(1u, 1u, offered, true).encode(nullptr, ReadyMessage::encoded_size), Status::too_large); }

TEST(ready_message_decode, refuses_a_sub_api_past_the_last_lane_and_stays_unchanged)
{ const std::uint32_t masks[] = {offered | 0x100u, 0x80000000u, 0xFFFFFFFFu};
  for (const std::uint32_t mask : masks) {
      std::uint8_t bytes[ReadyMessage::encoded_size] = {};
      CHECK_STATUS(ReadyMessage(1u, 1u, offered, false).encode(bytes, sizeof bytes), Status::ok);
      for (std::size_t i = 0u; i < 4u; i++) bytes[8u + i] = static_cast<std::uint8_t>(mask >> (8u * i));
      ReadyMessage decoded(7u, 7u, offered, true);
      CHECK_STATUS(decoded.decode(bytes, sizeof bytes, 0u), Status::malformed);
      CHECK_EQ(decoded.version(), 7u);
      CHECK_EQ(decoded.sub_apis(), offered);
      CHECK(decoded.shares_memory());
  } }

TEST(ready_message_decode, refuses_a_shared_memory_answer_that_is_neither_yes_nor_no_and_stays_unchanged)
{ const std::uint32_t answers[] = {2u, 0x100u, 0x80000001u, 0xFFFFFFFFu};
  for (const std::uint32_t answer : answers) {
      std::uint8_t bytes[ReadyMessage::encoded_size] = {};
      CHECK_STATUS(ReadyMessage(1u, 1u, offered, false).encode(bytes, sizeof bytes), Status::ok);
      for (std::size_t i = 0u; i < 4u; i++) bytes[12u + i] = static_cast<std::uint8_t>(answer >> (8u * i));
      ReadyMessage decoded(7u, 7u, 0u, false);
      CHECK_STATUS(decoded.decode(bytes, sizeof bytes, 0u), Status::malformed);
      CHECK_EQ(decoded.version(), 7u);
      CHECK_EQ(decoded.sub_apis(), 0u);
      CHECK(!decoded.shares_memory());
  } }

TEST(ready_message_decode, any_descriptor_other_length_or_no_bytes_is_malformed)
{ std::uint8_t bytes[ReadyMessage::encoded_size + 1u] = {};
  CHECK_STATUS(ReadyMessage(1u, 1u, offered, true).encode(bytes, sizeof bytes), Status::ok);
  ReadyMessage decoded;
  CHECK_STATUS(decoded.decode(bytes, ReadyMessage::encoded_size, 1u), Status::malformed);
  CHECK_STATUS(decoded.decode(bytes, ReadyMessage::encoded_size - 1u, 0u), Status::malformed);
  CHECK_STATUS(decoded.decode(bytes, ReadyMessage::encoded_size + 1u, 0u), Status::malformed);
  CHECK_STATUS(decoded.decode(nullptr, ReadyMessage::encoded_size, 0u), Status::malformed);
  CHECK_EQ(decoded.version(), 0u); }

TEST(ready_message_decode, survives_the_hostile_sweep)
{ std::uint8_t bytes[ReadyMessage::encoded_size] = {};
  CHECK_STATUS(ReadyMessage(2u, 9u, offered, true).encode(bytes, sizeof bytes), Status::ok);
  const av::HostileSweep sweep(rejects, bytes, sizeof bytes);
  sweep.run();
  CHECK(sweep.cases_run() > 128u);
  const std::uint32_t acceptable = 64u + 8u + 1u + 1u + 1u;
  CHECK_EQ(sweep.rejections(), sweep.cases_run() - acceptable); }
