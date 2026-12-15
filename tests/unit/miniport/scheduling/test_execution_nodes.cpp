#include "miniport/scheduling/execution_nodes.hpp"

#include "core/support/status.hpp"
#include "core/trace/state_writer.hpp"
#include "harness/dxgkrnl/fake_dxgkrnl_adapter.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"
#include "harness/platform/violation.hpp"
#include "harness/virtio/fake_virtio_gpu_function.hpp"
#include "miniport/driver/dxgkrnl_interface.hpp"
#include "miniport/driver/interrupt_notification.hpp"

#include <cstdint>
#include <cstring>

namespace av {

struct ExecutionNodeProbe {
    explicit ExecutionNodeProbe(ExecutionNode &target) : node(target) {}
    void set_count(std::uint32_t count) { node.count_ = count; }
    ExecutionNode &node;
};

}

using av::DxgkrnlInterface;
using av::ExecutionNode;
using av::ExecutionNodes;
using av::FakeDxgkrnlAdapter;
using av::FakeVirtioGpuFunction;
using av::InterruptNotification;
using av::Irql;
using av::MockPlatform;
using av::Status;
using av::Violation;

namespace {

class Fixture {
public:
    Fixture() : dxgkrnl_(platform_, function_), interface_(platform_), notification_(platform_, interface_), nodes_(platform_)
    {
        if (interface_.initialize(&dxgkrnl_.record()) != Status::ok)
            av::TestRegistry::instance().record_failure(__FILE__, __LINE__, "interface");
        platform_.set_irql(Irql::dispatch);
    }
    ~Fixture() { platform_.set_irql(Irql::passive); }

    MockPlatform          &platform() { return platform_; }
    FakeDxgkrnlAdapter    &dxgkrnl() { return dxgkrnl_; }
    InterruptNotification &notification() { return notification_; }
    ExecutionNodes        &nodes() { return nodes_; }

private:
    MockPlatform          platform_;
    FakeVirtioGpuFunction function_;
    FakeDxgkrnlAdapter    dxgkrnl_;
    DxgkrnlInterface      interface_;
    InterruptNotification notification_;
    ExecutionNodes        nodes_;
};

}

TEST(execution_nodes_find, every_ordinal_below_the_count_is_a_node_of_its_own_and_the_next_is_none)
{ Fixture fixture;
  for (std::uint32_t ordinal = 0u; ordinal < ExecutionNodes::count; ordinal++) {
      CHECK(fixture.nodes().find(ordinal) != nullptr);
      for (std::uint32_t other = 0u; other < ordinal; other++)
          CHECK(fixture.nodes().find(other) != fixture.nodes().find(ordinal));
  }
  CHECK(fixture.nodes().find(ExecutionNodes::count) == nullptr); }

TEST(execution_nodes_complete, a_packet_held_on_one_node_does_not_hold_another_node_s_packet)
{ Fixture fixture;
  int owner = 0;
  CHECK_STATUS(fixture.nodes().find(0u)->submit(1u, &owner, 9u), Status::ok);
  CHECK_STATUS(fixture.nodes().find(3u)->submit(1u), Status::ok);
  std::uint32_t returned = 99u;
  CHECK_STATUS(fixture.nodes().complete(fixture.notification(), returned), Status::ok);
  CHECK_EQ(returned, 0u);
  CHECK_EQ(fixture.dxgkrnl().interrupts(), 1u);
  CHECK_EQ(fixture.dxgkrnl().interrupt(0u).FenceId, 1u);
  CHECK_EQ(fixture.dxgkrnl().interrupt(0u).Argument1, 3u);
  CHECK(fixture.nodes().completed() == 1u);
  CHECK_EQ(fixture.nodes().find(0u)->pending(), 1u);
  CHECK(fixture.nodes().invariants_hold()); }

TEST(execution_nodes_finish, an_owner_s_packets_are_finished_on_every_node_they_wait_on)
{ Fixture fixture;
  int owner = 0;
  int other = 0;
  CHECK_STATUS(fixture.nodes().find(1u)->submit(4u, &owner, 2u), Status::ok);
  CHECK_STATUS(fixture.nodes().find(6u)->submit(7u, &owner, 3u), Status::ok);
  CHECK_STATUS(fixture.nodes().find(6u)->submit(8u, &other, 3u), Status::ok);
  fixture.nodes().finish(&owner, 3u);
  std::uint32_t returned = 0u;
  CHECK_STATUS(fixture.nodes().complete(fixture.notification(), returned), Status::ok);
  CHECK_EQ(fixture.dxgkrnl().interrupts(), 2u);
  CHECK_EQ(fixture.dxgkrnl().interrupt(0u).Argument1, 1u);
  CHECK_EQ(fixture.dxgkrnl().interrupt(1u).Argument1, 6u);
  CHECK_EQ(fixture.dxgkrnl().interrupt(1u).FenceId, 7u);
  CHECK(fixture.nodes().completed() == 2u);
  CHECK_EQ(fixture.nodes().find(6u)->pending(), 1u); }

TEST(execution_nodes_complete, counts_what_every_node_gave_back_and_answers_the_first_refusal)
{ Fixture fixture;
  int owner = 0;
  CHECK_STATUS(fixture.nodes().find(2u)->submit(1u, &owner, 9u), Status::ok);
  CHECK_STATUS(fixture.nodes().find(2u)->preempt(5u), Status::ok);
  CHECK_STATUS(fixture.nodes().find(5u)->submit(1u, &owner, 9u), Status::ok);
  CHECK_STATUS(fixture.nodes().find(5u)->submit(2u, &owner, 9u), Status::ok);
  CHECK_STATUS(fixture.nodes().find(5u)->preempt(6u), Status::ok);
  std::uint32_t returned = 0u;
  CHECK_STATUS(fixture.nodes().complete(fixture.notification(), returned), Status::ok);
  CHECK_EQ(returned, 3u);
  CHECK_EQ(fixture.dxgkrnl().interrupts(), 2u);
  CHECK_EQ(fixture.dxgkrnl().interrupt(0u).Argument2, 2u);
  CHECK_EQ(fixture.dxgkrnl().interrupt(1u).Argument2, 5u);
  CHECK_STATUS(fixture.nodes().find(0u)->submit(1u), Status::ok);
  CHECK_STATUS(fixture.nodes().find(4u)->submit(1u), Status::ok);
  fixture.dxgkrnl().refuse_synchronize(0xC0000017u);
  CHECK_STATUS(fixture.nodes().complete(fixture.notification(), returned), Status::no_memory);
  CHECK_EQ(returned, 0u);
  CHECK_EQ(fixture.nodes().find(4u)->pending(), 0u); }

TEST(execution_nodes_release_overdue, lets_go_on_every_node_and_names_each_owner_in_the_room_given)
{ Fixture fixture;
  int first = 0;
  int second = 0;
  int third = 0;
  CHECK_STATUS(fixture.nodes().find(0u)->submit(1u, &first, 9u), Status::ok);
  CHECK_STATUS(fixture.nodes().find(3u)->submit(1u, &second, 9u), Status::ok);
  CHECK_STATUS(fixture.nodes().find(7u)->submit(1u, &third, 9u), Status::ok);
  void         *owners[2] = {};
  std::uint32_t named = 99u;
  CHECK_EQ(fixture.nodes().release_overdue(fixture.platform().interrupt_time(), owners, 2u, named), 0u);
  CHECK_EQ(named, 0u);
  fixture.platform().advance_time(ExecutionNode::overdue_after);
  CHECK_EQ(fixture.nodes().release_overdue(fixture.platform().interrupt_time(), owners, 2u, named), 3u);
  CHECK_EQ(named, 2u);
  CHECK(owners[0] == &first);
  CHECK(owners[1] == &second);
  std::uint32_t returned = 0u;
  CHECK_STATUS(fixture.nodes().complete(fixture.notification(), returned), Status::ok);
  CHECK_EQ(fixture.dxgkrnl().interrupts(), 3u); }

TEST(execution_nodes_responsive, a_node_whose_packet_has_not_moved_is_the_only_one_that_stopped_answering)
{ Fixture fixture;
  int owner = 0;
  CHECK_STATUS(fixture.nodes().find(2u)->submit(1u, &owner, 9u), Status::ok);
  CHECK(fixture.nodes().responsive(2u));
  CHECK(!fixture.nodes().responsive(2u));
  CHECK(fixture.nodes().responsive(1u));
  CHECK(fixture.nodes().responsive(1u));
  CHECK(fixture.nodes().responsive(ExecutionNodes::count)); }

TEST(execution_nodes_reset, every_node_refuses_packets_until_the_restart)
{ Fixture fixture;
  CHECK_STATUS(fixture.nodes().find(6u)->submit(1u), Status::ok);
  fixture.nodes().reset();
  CHECK(fixture.nodes().invariants_hold());
  for (std::uint32_t ordinal = 0u; ordinal < ExecutionNodes::count; ordinal++) {
      CHECK_EQ(fixture.nodes().find(ordinal)->pending(), 0u);
      CHECK_STATUS(fixture.nodes().find(ordinal)->submit(2u), Status::invalid_state);
  }
  fixture.nodes().restart();
  for (std::uint32_t ordinal = 0u; ordinal < ExecutionNodes::count; ordinal++)
      CHECK_STATUS(fixture.nodes().find(ordinal)->submit(2u), Status::ok); }

TEST(execution_nodes_report, writes_every_node_under_its_ordinal)
{ Fixture fixture;
  char            bytes[4096];
  av::StateWriter writer(bytes, sizeof bytes);
  fixture.nodes().report(writer);
  CHECK(std::strstr(writer.dump(), "execution_node/0 busy=false") != nullptr);
  CHECK(std::strstr(writer.dump(), "execution_node/7 busy=false") != nullptr);
  CHECK(std::strstr(writer.dump(), "execution_node/8 ") == nullptr); }

TEST(execution_nodes_invariants, one_node_that_does_not_hold_fails_them_all)
{ Fixture fixture;
  CHECK(fixture.nodes().invariants_hold());
  av::ExecutionNodeProbe probe(*fixture.nodes().find(7u));
  probe.set_count(ExecutionNode::capacity + 1u);
  CHECK(!fixture.nodes().invariants_hold());
  probe.set_count(0u); }

TEST(execution_nodes, is_dispatch_at_most)
{ Fixture fixture;
  fixture.platform().set_irql(Irql::isr);
  void         *owners[1] = {};
  std::uint32_t named = 0u;
  std::uint32_t returned = 0u;
  static_cast<void>(fixture.nodes().find(0u));
  static_cast<void>(fixture.nodes().responsive(0u));
  fixture.nodes().finish(nullptr, 0u);
  static_cast<void>(fixture.nodes().release_overdue(0u, owners, 1u, named));
  static_cast<void>(fixture.nodes().complete(fixture.notification(), returned));
  static_cast<void>(fixture.nodes().completed());
  fixture.nodes().reset();
  fixture.nodes().restart();
  fixture.platform().set_irql(Irql::dispatch);
  CHECK(fixture.platform().claim(Violation::irql_ceiling));
  while (fixture.platform().claim(Violation::irql_ceiling)) {}
  while (fixture.platform().claim(Violation::lock_order)) {} }
