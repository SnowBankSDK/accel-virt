#include "core/support/status.hpp"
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

TEST(host_watch, reads_the_completion_and_the_fault_from_the_page)
{ Device device;
  device.watch().read_page(device.page());
  CHECK(device.watch().reads_page());
  device.write(FencePage(7u, 9u));
  CHECK_EQ(device.watch().completed(), 7u);
  CHECK(!device.watch().faulted());
  CHECK_EQ(device.watch().fault_code(), 0u);
  device.write(FencePage(7u, 9u, 6u));
  CHECK(device.watch().faulted());
  CHECK_EQ(device.watch().fault_code(), 6u);
  device.write(FencePage(7u, 9u, 7u));
  CHECK_EQ(device.watch().fault_code(), 7u);
  device.watch().read_page(nullptr);
  CHECK(!device.watch().faulted());
  CHECK_EQ(device.watch().fault_code(), 0u);
  CHECK_EQ(device.watch().completed(), 0u); }

TEST(host_watch, reads_the_head_from_the_ring_and_the_progress_and_the_beat_from_the_page)
{ Device device;
  device.take_to(64u);
  CHECK_EQ(device.watch().head(), 64u);
  CHECK_EQ(device.watch().progress(), 0u);
  CHECK_EQ(device.watch().beat(), 0u);
  device.watch().read_page(device.page());
  device.write(FencePage(7u, 9u).beating(5u));
  CHECK_EQ(device.watch().progress(), 9u);
  CHECK_EQ(device.watch().beat(), 5u); }
