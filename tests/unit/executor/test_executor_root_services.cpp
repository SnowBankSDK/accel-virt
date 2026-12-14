#include "core/log/driver_log.hpp"
#include "device/abi/av_executor.h"
#include "executor/context_session.hpp"
#include "executor/executor_root.hpp"
#include "harness/executor/executor_root_probe.hpp"
#include "harness/executor/mock_host_apis.hpp"
#include "harness/executor/root_under_test.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"
#include "proto/submission/lease_record.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

using av::ContextSession;
using av::ExecutorRoot;
using av::LeaseRecord;
using av::Status;

namespace {

constexpr std::uint8_t intel[16] = {0x86, 0x80, 0xa6, 0x46, 0x0c, 0, 0, 0, 0, 0x02, 0, 0, 0, 0, 0, 0};
constexpr std::uint64_t mib = 1ull << 20;
constexpr std::uint32_t device = static_cast<std::uint32_t>(LeaseRecord::Kind::device);

class Opened {
public:
    Opened()
    {
        apis_.add_gpu(intel, AV_EXECUTOR_SUB_API_VULKAN);
        apis_.ledger().learn(64 * mib);
        status_ = held_->initialize(apis_);
    }

    Status             status() const { return status_; }
    ExecutorRoot      &root() { return *held_; }
    av::RootUnderTest &held() { return held_; }
    av::MockHostApis  &apis() { return apis_; }

private:
    av::MockHostApis  apis_;
    av::RootUnderTest held_;
    Status            status_ = Status::ok;
};

class QuietLog {
public:
    QuietLog() : sink_(), lines_(sink_, "t: ") {}
    av::DriverLog &lines() { return lines_; }

private:
    av::RecordingLog sink_;
    av::DriverLog    lines_;
};

}

TEST(executor_root_lease, a_session_extends_its_lease_from_its_gpus_ledger_and_returns_it_and_a_stranger_extends_and_returns_nothing)
{ Opened opened;
  CHECK_STATUS(opened.status(), Status::ok);
  ContextSession *const session = opened.held().open(AV_EXECUTOR_SUB_API_VULKAN, intel);
  CHECK(session != nullptr);
  const std::uint64_t opening = opened.apis().ledger().used();
  CHECK_EQ(opening, LeaseRecord::initial_bytes[device]);
  CHECK_EQ(opened.root().extend_lease(session, device, 8 * mib, 0u), 8 * mib);
  CHECK_EQ(opened.apis().ledger().used(), opening + 8 * mib);
  CHECK_EQ(session->lease().idle(LeaseRecord::Kind::device), opening + 8 * mib);
  opened.root().return_lease(session, device, 8 * mib);
  CHECK_EQ(opened.apis().ledger().used(), opening);
  CHECK_EQ(session->lease().idle(LeaseRecord::Kind::device), opening);
  QuietLog       quiet;
  ContextSession stranger(quiet.lines());
  CHECK_EQ(opened.root().extend_lease(&stranger, device, mib, 0u), 0u);
  CHECK_EQ(opened.root().extend_lease(nullptr, device, mib, 0u), 0u);
  opened.root().return_lease(&stranger, device, opening);
  opened.root().return_lease(nullptr, device, opening);
  CHECK_EQ(opened.apis().ledger().used(), opening);
  CHECK_EQ(session->lease().idle(LeaseRecord::Kind::device), opening); }

TEST(executor_root_lease, a_lease_the_ledger_cannot_hold_falls_back_to_the_least_and_an_unknown_kind_gets_nothing)
{ Opened opened;
  ContextSession *const session = opened.held().open(AV_EXECUTOR_SUB_API_VULKAN, intel);
  CHECK(session != nullptr);
  const std::uint64_t opening = opened.apis().ledger().used();
  CHECK_EQ(opened.root().extend_lease(session, device, 128 * mib, 4 * mib), 4 * mib);
  CHECK_EQ(opened.apis().ledger().used(), opening + 4 * mib);
  CHECK_EQ(opened.root().extend_lease(session, LeaseRecord::kinds, mib, 0u), 0u);
  opened.root().return_lease(session, LeaseRecord::kinds, mib);
  CHECK_EQ(opened.apis().ledger().used(), opening + 4 * mib); }

TEST(executor_root_lease, a_lease_that_does_not_fit_waits_for_a_closing_session_to_give_its_memory_back)
{ Opened opened;
  ContextSession *const leaving = opened.held().open(AV_EXECUTOR_SUB_API_VULKAN, intel);
  ContextSession *const asking = opened.held().open(AV_EXECUTOR_SUB_API_VULKAN, intel);
  CHECK(leaving != nullptr && asking != nullptr);
  std::uint64_t room = 32 * mib;
  while (room > mib && opened.root().extend_lease(leaving, device, room, 0u) == 0u) room /= 2u;
  CHECK(room > mib);
  av::ExecutorRootProbe probe(opened.root());
  probe.mark_closing(*leaving, true);
  std::thread closes([&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(60));
      opened.root().return_lease(leaving, device, room);
      probe.mark_closing(*leaving, false);
  });
  const auto began = std::chrono::steady_clock::now();
  CHECK_EQ(opened.root().extend_lease(asking, device, room, room), room);
  const auto waited = std::chrono::steady_clock::now() - began;
  closes.join();
  CHECK(waited >= std::chrono::milliseconds(40));
  CHECK(waited < std::chrono::milliseconds(900)); }

TEST(executor_root_lease, a_lease_that_does_not_fit_is_refused_at_once_with_no_session_closing_and_after_a_teardowns_time_with_one_that_gives_nothing_back)
{ Opened opened;
  ContextSession *const holding = opened.held().open(AV_EXECUTOR_SUB_API_VULKAN, intel);
  ContextSession *const asking = opened.held().open(AV_EXECUTOR_SUB_API_VULKAN, intel);
  CHECK(holding != nullptr && asking != nullptr);
  std::uint64_t room = 32 * mib;
  while (room > mib && opened.root().extend_lease(holding, device, room, 0u) == 0u) room /= 2u;
  CHECK(room > mib);
  auto began = std::chrono::steady_clock::now();
  CHECK_EQ(opened.root().extend_lease(asking, device, room, room), 0u);
  CHECK(std::chrono::steady_clock::now() - began < std::chrono::milliseconds(200));
  av::ExecutorRootProbe probe(opened.root());
  probe.mark_closing(*holding, true);
  began = std::chrono::steady_clock::now();
  CHECK_EQ(opened.root().extend_lease(asking, device, room, room), 0u);
  const auto waited = std::chrono::steady_clock::now() - began;
  CHECK(waited >= std::chrono::nanoseconds(ExecutorRoot::teardown_nanoseconds) - std::chrono::milliseconds(50));
  CHECK(waited < std::chrono::nanoseconds(ExecutorRoot::teardown_nanoseconds) + std::chrono::seconds(1));
  probe.mark_closing(*holding, false); }

TEST(executor_root_watch, a_watcher_waits_while_there_is_nothing_to_reap_returns_once_the_root_stops_watching_and_one_started_later_returns_at_once)
{ Opened opened;
  std::atomic<std::uint32_t> returned{0u};
  std::thread wedged([&] {
      opened.root().watch_wedged();
      returned++;
  });
  std::thread closing([&] {
      opened.root().watch_closing();
      returned++;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  CHECK_EQ(returned.load(), 0u);
  opened.root().stop_watching();
  wedged.join();
  closing.join();
  CHECK_EQ(returned.load(), 2u);
  CHECK_EQ(opened.root().closing(), 0u);
  CHECK_EQ(opened.root().wedged(), 0u);
  opened.root().watch_wedged();
  opened.root().watch_closing();
  CHECK_EQ(opened.root().live(), 0u); }
