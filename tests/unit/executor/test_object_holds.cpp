#include "executor/object_holds.hpp"
#include "harness/executor/counted_object.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"
#include "harness/platform/mock_platform.hpp"

#include <cstdint>

using av::CountedObject;
using av::Status;

namespace {

class CountingPin {
public:
    void took_resource() { taken++; }
    void let_go_resource(std::uint64_t mark)
    {
        let_go++;
        last_mark = mark;
    }

    std::uint32_t taken = 0u;
    std::uint32_t let_go = 0u;
    std::uint64_t last_mark = UINT64_MAX;
};

using Holds = av::ObjectHolds<CountedObject, CountingPin>;
using Unpinned = av::ObjectHolds<CountedObject, void>;

constexpr std::uint64_t list = 0x10u;
constexpr std::uint64_t other_list = 0x20u;

}

TEST(object_holds, a_held_object_gains_one_reference_per_list_and_a_list_released_after_its_mark_lets_it_go)
{ av::MockPlatform platform;
  Holds        holds(platform);
  CountedObject object;
  CountingPin   pin;
  CHECK_STATUS(holds.hold(list, &object, &pin), Status::ok);
  CHECK_STATUS(holds.hold(list, &object, nullptr), Status::ok);
  CHECK_STATUS(holds.hold(other_list, &object, nullptr), Status::ok);
  CHECK_EQ(object.references(), 3u);
  CHECK(holds.holding(list, &object));
  CHECK(holds.known(other_list));
  CHECK_EQ(holds.lists(), 2u);
  holds.submitted(list, 5u);
  CHECK_EQ(holds.mark_of(list), 5u);
  CHECK_STATUS(holds.release_list(list, 5u), Status::ok);
  CHECK_EQ(object.references(), 2u);
  CHECK_EQ(pin.let_go, 1u);
  CHECK_EQ(pin.last_mark, 5u);
  CHECK(!holds.known(list));
  CHECK_EQ(holds.retired(), 0u);
  CHECK(holds.invariants_hold());
  holds.release_all();
  CHECK_EQ(object.references(), 1u); }

TEST(object_holds, a_list_released_before_the_gpu_reaches_its_mark_retires_its_objects_until_a_reap_reaches_it)
{ av::MockPlatform platform;
  Holds        holds(platform);
  CountedObject early, late;
  CHECK_STATUS(holds.hold(list, &late, nullptr), Status::ok);
  CHECK_STATUS(holds.hold(other_list, &early, nullptr), Status::ok);
  holds.submitted(list, 9u);
  holds.submitted(other_list, 4u);
  CHECK_STATUS(holds.release_list(list, 2u), Status::ok);
  CHECK_STATUS(holds.release_list(other_list, 2u), Status::ok);
  CHECK_EQ(holds.retired(), 2u);
  CHECK_EQ(late.references(), 2u);
  CHECK_EQ(early.references(), 2u);
  holds.reap(4u);
  CHECK_EQ(early.references(), 1u);
  CHECK_EQ(late.references(), 2u);
  CHECK(holds.invariants_hold());
  holds.reap(8u);
  CHECK_EQ(late.references(), 2u);
  holds.reap(9u);
  CHECK_EQ(late.references(), 1u);
  CHECK_EQ(holds.retired(), 0u); }

TEST(object_holds, releasing_an_unknown_list_is_nothing_and_a_retire_releases_at_once_only_when_reached)
{ av::MockPlatform platform;
  Holds        holds(platform);
  CHECK_STATUS(holds.release_list(0x99u, 0u), Status::ok);
  CountedObject done, pending;
  done.AddRef();
  pending.AddRef();
  CHECK_STATUS(holds.retire(&done, 3u, 3u), Status::ok);
  CHECK_EQ(done.references(), 1u);
  CHECK_STATUS(holds.retire(&pending, 4u, 3u), Status::ok);
  CHECK_EQ(pending.references(), 2u);
  CHECK_EQ(holds.retired(), 1u);
  CHECK_STATUS(holds.retire(nullptr, 1u, 1u), Status::invalid_parameter);
  holds.release_all();
  CHECK_EQ(pending.references(), 1u); }

TEST(object_holds, an_object_made_through_a_held_one_is_held_by_every_list_that_holds_its_maker_and_repins)
{ av::MockPlatform platform;
  Holds        holds(platform);
  CountedObject maker, made, stranger;
  CountingPin   pin;
  CHECK_STATUS(holds.hold(list, &maker, nullptr), Status::ok);
  CHECK_STATUS(holds.hold(other_list, &maker, nullptr), Status::ok);
  CHECK_STATUS(holds.inherit(&maker, &made, &pin), Status::ok);
  CHECK(holds.holding(list, &made));
  CHECK(holds.holding(other_list, &made));
  CHECK_EQ(made.references(), 3u);
  CHECK_EQ(pin.taken, 2u);
  CHECK_STATUS(holds.inherit(&stranger, &made, &pin), Status::ok);
  CHECK_EQ(made.references(), 3u);
  CHECK_STATUS(holds.inherit(&maker, nullptr, &pin), Status::invalid_parameter);
  holds.release_all();
  CHECK_EQ(made.references(), 1u);
  CHECK_EQ(maker.references(), 1u);
  CHECK_EQ(pin.let_go, 2u); }

TEST(object_holds, an_object_completed_on_a_submitted_list_is_let_go_early_and_one_not_yet_reached_stays)
{ av::MockPlatform platform;
  Holds        holds(platform);
  CountedObject object;
  CountingPin   pin;
  CHECK_STATUS(holds.hold(list, &object, &pin), Status::ok);
  CHECK_STATUS(holds.hold(other_list, &object, nullptr), Status::ok);
  holds.submitted(list, 3u);
  holds.submitted(other_list, 8u);
  holds.let_go_completed(&object, 5u);
  CHECK(!holds.holding(list, &object));
  CHECK(holds.holding(other_list, &object));
  CHECK_EQ(object.references(), 2u);
  CHECK_EQ(pin.let_go, 1u);
  CHECK_EQ(pin.last_mark, 3u);
  holds.release_all();
  CHECK_EQ(object.references(), 1u); }

TEST(object_holds, the_lists_and_their_objects_are_visited_and_forgetting_drops_them_without_a_release)
{ av::MockPlatform platform;
  Unpinned      holds(platform);
  CountedObject first, second;
  CHECK_STATUS(holds.hold(list, &first, nullptr), Status::ok);
  CHECK_STATUS(holds.hold(list, &second, nullptr), Status::ok);
  CHECK_STATUS(holds.hold(other_list, &second, nullptr), Status::ok);
  std::uint32_t lists = 0u;
  holds.for_each_list([&lists](std::uint64_t) { lists++; });
  CHECK_EQ(lists, 2u);
  std::uint32_t held = 0u;
  holds.for_each_held(list, [&held](CountedObject *) { held++; });
  CHECK_EQ(held, 2u);
  std::uint32_t pinned = 0u;
  holds.for_each_pinned(other_list, [&pinned](CountedObject *object, void *pin) {
      if (object != nullptr && pin == nullptr) pinned++;
  });
  CHECK_EQ(pinned, 1u);
  holds.for_each_held(0x99u, [&held](CountedObject *) { held++; });
  CHECK_EQ(held, 2u);
  holds.forget_all();
  CHECK_EQ(holds.lists(), 0u);
  CHECK_EQ(first.references(), 2u);
  CHECK_EQ(second.references(), 3u); }

TEST(object_holds, a_list_that_cannot_be_recorded_holds_nothing_and_lets_its_pin_go)
{ av::FailingBlocks blocks;
  Holds             holds(blocks);
  CountedObject     object;
  CountingPin       pin;
  blocks.fail_from(blocks.requests() + 1u);
  CHECK_STATUS(holds.hold(list, &object, &pin), Status::no_memory);
  CHECK_EQ(object.references(), 1u);
  CHECK_EQ(pin.let_go, 1u);
  CHECK_EQ(pin.last_mark, 0u);
  CHECK(!holds.known(list));
  CHECK(holds.invariants_hold()); }
