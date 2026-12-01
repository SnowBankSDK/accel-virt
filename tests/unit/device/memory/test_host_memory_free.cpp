#include "device/memory/host_memory_free.hpp"
#include "device/threading/errand_pool.hpp"
#include "device/threading/service_thread.hpp"
#include "harness/context/recording_context_plane.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/main_loop_pump.hpp"
#include "harness/host/mock_host.hpp"

#include <cstdint>

using av::HostMemoryFree;
using av::Status;

TEST(host_memory_free, frees_the_key_on_the_service_thread_and_returns_to_its_pool)
{ av::MockHost                host;
  av::RecordingContextPlane   plane;
  av::ErrandPool<HostMemoryFree> frees(host);
  av::ServiceThread           service(host);
  CHECK_STATUS(service.start(), Status::ok);
  CHECK_STATUS(frees.hand_off(plane, service, std::uint64_t{0x77u}), Status::ok);
  CHECK(av::pump_main_loop(host, [&frees] { return frees.live() == 0u; }));
  CHECK_EQ(plane.freed_count(), 1u);
  CHECK_EQ(plane.freed(0u), 0x77u);
  CHECK_EQ(service.outstanding(), 0u); }

TEST(host_memory_free, a_refused_hand_off_frees_nothing)
{ av::MockHost                host;
  av::RecordingContextPlane   plane;
  av::ErrandPool<HostMemoryFree> frees(host);
  av::ServiceThread           service(host);
  CHECK_STATUS(service.start(), Status::ok);
  plane.refuse_hand_off_at(1u);
  CHECK_STATUS(frees.hand_off(plane, service, std::uint64_t{0x77u}), Status::no_space);
  CHECK_EQ(frees.live(), 0u);
  CHECK_EQ(plane.freed_count(), 0u); }
