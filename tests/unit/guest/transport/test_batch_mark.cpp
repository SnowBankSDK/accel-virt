#include "core/support/status.hpp"
#include "guest/transport/batch_mark.hpp"
#include "guest/transport/host_watch.hpp"
#include "guest/transport/transport_ring.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/guest/mock_kmt.hpp"
#include "proto/submission/fence_page.hpp"
#include "proto/submission/ring_header.hpp"

#include <cstdint>
#include <cstring>

using av::BatchMark;
using av::FencePage;
using av::HostWatch;
using av::MockKmt;
using av::Status;
using av::TransportRing;

namespace {

constexpr std::uint8_t order = 12u;

struct Host {
    MockKmt       kmt;
    std::uint8_t  ring_bytes[32u + (1u << order)] = {};
    std::uint8_t  page[FencePage::encoded_size] = {};
    TransportRing ring;
    HostWatch     watch{kmt, ring};

    Host()
    {
        CHECK_STATUS(ring.initialize(ring_bytes, order), Status::ok);
        finish(0u);
    }
    void finish(std::uint64_t fence) { CHECK_STATUS(FencePage(fence, 0u).encode(page, sizeof page), Status::ok); }
    void fault(std::uint32_t code) { CHECK_STATUS(FencePage(0u, 0u, code).encode(page, sizeof page), Status::ok); }
    void lose(std::uint32_t code) { std::memcpy(ring_bytes + av::RingHeader::lost_at, &code, sizeof code); }
};

}

TEST(batch_mark, names_a_batch_only_with_a_device_a_context_and_a_fence)
{ MockKmt kmt;
  constexpr struct {
      std::uint32_t device;
      std::uint32_t context;
      std::uint64_t fence;
  } missing[] = {{0u, 2u, 3u}, {1u, 0u, 3u}, {1u, 2u, 0u}};
  for (const auto &row : missing) {
    const BatchMark mark(row.device, row.context, 4u, row.fence, nullptr);
    CHECK(!mark.waitable());
    CHECK_STATUS(mark.wait(kmt), Status::invalid_state);
  }
  CHECK(BatchMark(1u, 2u, 0u, 3u, nullptr).waitable());
  CHECK_EQ(BatchMark(1u, 2u, 4u, 3u, nullptr).fence(), 3u);
  CHECK_EQ(BatchMark().fence(), 0u);
  CHECK_EQ(kmt.calls(MockKmt::Call::wait_for_hw_queue) + kmt.calls(MockKmt::Call::wait_for_context), 0u); }

TEST(batch_mark, without_a_page_the_host_publishes_on_the_kernel_wait_is_all_that_finishes_a_mark)
{ Host host;
  CHECK(BatchMark(1u, 2u, 0u, 3u, nullptr).finished());
  CHECK(!BatchMark(1u, 2u, 0u, 3u, nullptr).lost());
  CHECK(BatchMark(1u, 2u, 0u, 3u, &host.watch).finished());
  CHECK(BatchMark().finished()); }

TEST(batch_mark, with_a_page_a_mark_is_finished_only_once_the_host_has_published_its_fence)
{ Host host;
  host.watch.read_page(host.page);
  const BatchMark mark(1u, 2u, 0u, 3u, &host.watch);
  CHECK(!mark.finished());
  host.finish(2u);
  CHECK(!mark.finished());
  host.finish(3u);
  CHECK(mark.finished());
  host.finish(9u);
  CHECK(mark.finished());
  CHECK(!mark.lost()); }

TEST(batch_mark, a_mark_is_lost_once_the_host_faults_or_the_ring_is_lost)
{ { Host host;
    host.watch.read_page(host.page);
    const BatchMark mark(1u, 2u, 0u, 3u, &host.watch);
    CHECK(!mark.lost());
    host.fault(7u);
    CHECK(mark.lost());
    CHECK(!mark.finished()); }
  { Host host;
    const BatchMark mark(1u, 2u, 0u, 3u, &host.watch);
    CHECK(!mark.lost());
    host.lose(5u);
    CHECK(mark.lost()); } }
