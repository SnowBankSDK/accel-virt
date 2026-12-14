#include "core/support/status.hpp"
#include "guest/kmt/pci_identity.hpp"
#include "guest/transport/batch_mark.hpp"
#include "guest/transport/host_watch.hpp"
#include "guest/transport/transport_ring.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/guest/mock_kmt.hpp"
#include "icd/common/frame_wait.hpp"
#include "icd/opengl/batch_ready.hpp"
#include "proto/submission/fence_page.hpp"

#include <cstdint>

using av::BatchMark;
using av::FencePage;
using av::HostWatch;
using av::MockKmt;
using av::Status;
using av::TransportRing;
using av::glicd::BatchReady;
using av::icd::FrameWait;

namespace {

constexpr std::uint8_t order = 12u;

struct Rig {
    MockKmt       kmt;
    std::uint8_t  ring_bytes[32u + (1u << order)] = {};
    std::uint8_t  page[FencePage::encoded_size] = {};
    TransportRing ring;
    HostWatch     watch{kmt, ring};
    BatchReady    ready{kmt};
    std::uint32_t device = 0u;
    std::uint32_t context = 0u;

    Rig()
    {
        kmt.add_adapter(av::PciIdentity(0x1AF4u, 0x1050u, 0x1AF4u, 0x5256u), 3200u);
        std::uint32_t adapters[1] = {};
        std::uint32_t count = 0u;
        CHECK_STATUS(kmt.enumerate_adapters(adapters, 1u, count), Status::ok);
        CHECK_STATUS(kmt.create_device(adapters[0], device), Status::ok);
        CHECK_STATUS(kmt.create_context(device, context), Status::ok);
        CHECK_STATUS(ring.initialize(ring_bytes, order), Status::ok);
        finish(0u);
        watch.read_page(page);
    }
    void      finish(std::uint64_t fence) { CHECK_STATUS(FencePage(fence, 0u).encode(page, sizeof page), Status::ok); }
    void      fault() { CHECK_STATUS(FencePage(0u, 0u, 7u).encode(page, sizeof page), Status::ok); }
    BatchMark mark(std::uint64_t fence) const { return BatchMark(device, context, 0u, fence, &watch); }
};

}

TEST(batch_ready, a_frame_whose_kernel_wait_returns_before_the_host_published_its_fence_is_not_drawn_yet)
{ Rig rig;
  CHECK(rig.ready.wait(rig.mark(3u)) == FrameWait::later);
  CHECK_EQ(rig.kmt.sleeps(), 1u);
  rig.finish(2u);
  CHECK(rig.ready.wait(rig.mark(3u)) == FrameWait::later);
  CHECK_EQ(rig.kmt.sleeps(), 2u);
  rig.finish(3u);
  CHECK(rig.ready.wait(rig.mark(3u)) == FrameWait::drawn);
  CHECK_EQ(rig.kmt.sleeps(), 2u);
  CHECK_EQ(rig.kmt.calls(MockKmt::Call::wait_for_context), 3u); }

TEST(batch_ready, a_frame_is_gone_once_its_host_faulted_and_later_while_the_kernel_wait_times_out)
{ Rig rig;
  rig.kmt.fail_first(MockKmt::Call::wait_for_context, 1u, BatchMark::wait_timed_out);
  CHECK(rig.ready.wait(rig.mark(3u)) == FrameWait::later);
  CHECK_EQ(rig.kmt.sleeps(), 0u);
  rig.kmt.fail_first(MockKmt::Call::wait_for_context, 1u, MockKmt::invalid_parameter);
  CHECK(rig.ready.wait(rig.mark(3u)) == FrameWait::gone);
  rig.fault();
  CHECK(rig.ready.wait(rig.mark(3u)) == FrameWait::gone);
  CHECK_EQ(rig.kmt.sleeps(), 0u); }

TEST(batch_ready, a_mark_without_a_host_page_is_drawn_by_its_kernel_wait)
{ Rig rig;
  CHECK(rig.ready.wait(BatchMark(rig.device, rig.context, 0u, 3u, nullptr)) == FrameWait::drawn);
  CHECK_EQ(rig.kmt.sleeps(), 0u); }
