#include "core/support/status.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/escape/vblank_count_record.hpp"
#include "proto/pages/vblank_record.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

using av::Status;
using av::VblankCountRecord;
using av::VblankRecord;

namespace {

constexpr std::uint64_t newest = 0x0102030405060708ull;
constexpr std::uint64_t newest_ns = 0x1112131415161718ull;
constexpr std::uint64_t reported = 0x0102030405060706ull;
constexpr std::uint64_t reported_ns = 0x1112131415161700ull;
constexpr std::uint64_t armed = 0x0102030405060701ull;

class Bytes {
public:
    explicit Bytes(const VblankCountRecord &record) { status_ = record.encode(bytes_, sizeof bytes_); }
    std::uint8_t *data() { return bytes_; }
    Status        status() const { return status_; }
    void          put(std::size_t at, std::uint8_t width, std::uint64_t value)
    { std::memcpy(bytes_ + at, &value, width); }

private:
    std::uint8_t bytes_[VblankCountRecord::encoded_size] = {};
    Status       status_ = Status::ok;
};

VblankCountRecord answer()
{
    return VblankCountRecord().answered(VblankRecord(0u, newest, newest_ns, 60000u),
                                        VblankRecord(0u, reported, reported_ns, 60000u), armed);
}

}

TEST(vblank_count_record, a_request_is_its_head_and_nothing_counted)
{ Bytes bytes{VblankCountRecord()};
  CHECK_STATUS(bytes.status(), Status::ok);
  const std::uint8_t expected[8] = {'A', 'V', 'G', 0, 1u, 0u, 0u, 0u};
  CHECK(std::memcmp(bytes.data(), expected, sizeof expected) == 0);
  for (std::size_t at = 8u; at < VblankCountRecord::encoded_size; at++) CHECK_EQ(bytes.data()[at], 0u);
  VblankCountRecord decoded;
  CHECK_STATUS(decoded.decode(bytes.data(), VblankCountRecord::encoded_size), Status::ok);
  CHECK_EQ(decoded.newest(), 0u);
  CHECK_EQ(decoded.reported(), 0u);
  CHECK_EQ(decoded.armed(), 0u); }

TEST(vblank_count_record, the_answer_carries_each_count_where_the_contract_puts_it)
{ Bytes bytes{answer()};
  CHECK_STATUS(bytes.status(), Status::ok);
  std::uint64_t fields[5] = {};
  std::memcpy(fields, bytes.data() + 8u, sizeof fields);
  CHECK_EQ(fields[0], newest);
  CHECK_EQ(fields[1], newest_ns);
  CHECK_EQ(fields[2], reported);
  CHECK_EQ(fields[3], reported_ns);
  CHECK_EQ(fields[4], armed);
  VblankCountRecord read;
  CHECK_STATUS(read.read_answer(bytes.data(), VblankCountRecord::encoded_size), Status::ok);
  CHECK_EQ(read.newest(), newest);
  CHECK_EQ(read.newest_ns(), newest_ns);
  CHECK_EQ(read.reported(), reported);
  CHECK_EQ(read.reported_ns(), reported_ns);
  CHECK_EQ(read.armed(), armed);
  VblankCountRecord request;
  CHECK_STATUS(request.decode(bytes.data(), VblankCountRecord::encoded_size), Status::malformed);
  CHECK_EQ(request.newest(), 0u); }

TEST(vblank_count_record, every_field_is_judged)
{ struct Case { const char *what; std::size_t at; std::uint8_t width; std::uint64_t value; };
  const Case heads[] = {
      {"magic", 0u, 4u, 0x00475642u},
      {"version 0", 4u, 2u, 0u},
      {"version 2", 4u, 2u, 2u},
      {"reserved", 6u, 2u, 1u},
  };
  for (const Case &one : heads) {
      Bytes request{VblankCountRecord()};
      request.put(one.at, one.width, one.value);
      VblankCountRecord decoded;
      CHECK_STATUS(decoded.decode(request.data(), VblankCountRecord::encoded_size), Status::malformed);
      Bytes answered{answer()};
      answered.put(one.at, one.width, one.value);
      CHECK_STATUS(decoded.read_answer(answered.data(), VblankCountRecord::encoded_size), Status::malformed);
      CHECK_EQ(decoded.newest(), 0u);
  }
  const std::size_t counts[] = {8u, 16u, 24u, 32u, 40u};
  for (const std::size_t at : counts) {
      Bytes request{VblankCountRecord()};
      request.put(at, 8u, 1u);
      VblankCountRecord decoded;
      CHECK_STATUS(decoded.decode(request.data(), VblankCountRecord::encoded_size), Status::malformed);
      CHECK_STATUS(decoded.read_answer(request.data(), VblankCountRecord::encoded_size), Status::ok);
  } }

TEST(vblank_count_record, a_record_of_any_other_length_is_refused)
{ Bytes bytes{answer()};
  VblankCountRecord decoded;
  CHECK_STATUS(decoded.decode(bytes.data(), VblankCountRecord::encoded_size - 1u), Status::malformed);
  CHECK_STATUS(decoded.read_answer(bytes.data(), VblankCountRecord::encoded_size - 1u), Status::malformed);
  std::uint8_t longer[VblankCountRecord::encoded_size + 8u] = {};
  std::memcpy(longer, bytes.data(), VblankCountRecord::encoded_size);
  CHECK_STATUS(decoded.read_answer(longer, sizeof longer), Status::malformed);
  CHECK_EQ(decoded.reported(), 0u);
  CHECK_STATUS(answer().encode(longer, VblankCountRecord::encoded_size - 1u), Status::too_large); }
