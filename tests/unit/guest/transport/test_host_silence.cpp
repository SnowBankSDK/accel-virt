#include "core/support/status.hpp"
#include "guest/transport/host_silence.hpp"
#include "guest/transport/host_watch.hpp"
#include "guest/transport/transport_ring.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/guest/mock_kmt.hpp"
#include "proto/submission/fence_page.hpp"
#include "proto/submission/ring_header.hpp"
#include "proto/wire/wire_writer.hpp"

#include <cstdint>
#include <cstring>

using av::FencePage;
using av::HostSilence;
using av::HostWatch;
using av::MockKmt;
using av::Status;
using av::TransportRing;
using av::WireWriter;

namespace {

constexpr std::uint8_t  order = 12u;
constexpr std::uint64_t second = MockKmt::ticks_per_second;

class Device {
public:
    Device() : ring_bytes_{}, page_{}, ring_(), watch_(ring_)
    {
        CHECK_STATUS(ring_.initialize(ring_bytes_, order), Status::ok);
        CHECK_STATUS(FencePage(0u, 0u).encode(page_, sizeof page_), Status::ok);
        kmt_.reads_clock(nullptr, 0u);
    }

    HostWatch &watch() { return watch_; }
    MockKmt   &kmt() { return kmt_; }
    const std::uint8_t *page() const { return page_; }

    void lose(std::uint32_t code) { std::memcpy(ring_bytes_ + av::RingHeader::lost_at, &code, sizeof code); }
    void take_to(std::uint64_t head) { WireWriter(ring_bytes_ + 16u, 8u).write_u64(head); }
    void write(const FencePage &page) { CHECK_STATUS(page.encode(page_, sizeof page_), Status::ok); }
    void pass(std::uint64_t seconds)
    {
        std::uint64_t frequency = 0u;
        kmt_.reads_clock(nullptr, seconds * second);
        static_cast<void>(kmt_.performance_counter(frequency));
        kmt_.reads_clock(nullptr, 0u);
    }

private:
    MockKmt       kmt_;
    std::uint8_t  ring_bytes_[32u + (1u << order)];
    std::uint8_t  page_[FencePage::encoded_size];
    TransportRing ring_;
    HostWatch     watch_;
};

}

TEST(host_silence, without_a_page_only_the_head_is_watched)
{ Device device;
  CHECK(!device.watch().reads_page());
  CHECK_EQ(device.watch().completed(), 0u);
  CHECK(!device.watch().faulted());
  HostSilence silence(device.kmt(), device.watch());
  device.pass(HostSilence::longest_seconds - 1u);
  CHECK(silence.keeps_waiting());
  device.take_to(64u);
  CHECK(silence.keeps_waiting());
  device.pass(HostSilence::longest_seconds - 1u);
  CHECK(silence.keeps_waiting());
  device.pass(1u);
  CHECK(!silence.keeps_waiting()); }

TEST(host_silence, each_published_word_alone_is_a_host_at_work)
{ const FencePage moves[] = {FencePage(1u, 0u), FencePage(0u, 1u), FencePage(0u, 0u).beating(1u)};
  for (const FencePage &move : moves) {
      Device device;
      device.watch().read_page(device.page());
      HostSilence silence(device.kmt(), device.watch());
      device.pass(HostSilence::longest_seconds - 1u);
      CHECK(silence.keeps_waiting());
      device.write(move);
      CHECK(silence.keeps_waiting());
      device.pass(HostSilence::longest_seconds - 1u);
      CHECK(silence.keeps_waiting());
      device.pass(1u);
      CHECK(!silence.keeps_waiting());
  } }

TEST(host_silence, a_context_its_kernel_lost_ends_the_wait_at_once_with_the_kernel_s_reason)
{ for (int paged = 0; paged < 2; paged++) {
      Device device;
      if (paged != 0) device.watch().read_page(device.page());
      HostSilence silence(device.kmt(), device.watch());
      CHECK(silence.keeps_waiting());
      CHECK(!device.watch().faulted());
      CHECK_EQ(device.watch().fault_code(), 0u);
      device.lose(4u);
      CHECK(device.watch().faulted());
      CHECK(!silence.keeps_waiting());
      CHECK_EQ(device.watch().fault_code(), 4u);
      if (paged != 0) {
          device.write(FencePage(7u, 9u, 6u));
          CHECK_EQ(device.watch().fault_code(), 6u);
      }
  } }

TEST(host_silence, a_faulted_page_ends_the_wait_at_once)
{ Device device;
  device.watch().read_page(device.page());
  HostSilence silence(device.kmt(), device.watch());
  device.write(FencePage(3u, 4u, 7u).beating(9u));
  CHECK(!silence.keeps_waiting()); }

TEST(host_silence, a_new_wait_counts_the_silence_afresh_from_what_is_published_then)
{ Device device;
  device.watch().read_page(device.page());
  HostSilence silence(device.kmt(), device.watch());
  CHECK(silence.keeps_waiting());
  device.pass(HostSilence::longest_seconds);
  CHECK(!silence.keeps_waiting());
  device.write(FencePage(0u, 0u).beating(5u));
  HostSilence afresh(device.kmt(), device.watch());
  device.pass(HostSilence::longest_seconds);
  CHECK(afresh.keeps_waiting());
  device.pass(HostSilence::longest_seconds);
  CHECK(!afresh.keeps_waiting()); }

TEST(host_silence, a_clock_with_no_frequency_ends_the_wait)
{ Device device;
  device.kmt().set_frequency(0u);
  HostSilence silence(device.kmt(), device.watch());
  CHECK(!silence.keeps_waiting()); }

TEST(host_silence, a_wait_is_not_ended_by_the_clock_of_another_wait)
{ Device device;
  device.watch().read_page(device.page());
  HostSilence early(device.kmt(), device.watch());
  CHECK(early.keeps_waiting());
  device.pass(HostSilence::longest_seconds - 1u);
  HostSilence late(device.kmt(), device.watch());
  CHECK(late.keeps_waiting());
  CHECK(early.keeps_waiting());
  device.pass(1u);
  CHECK(!early.keeps_waiting());
  CHECK(late.keeps_waiting()); }
