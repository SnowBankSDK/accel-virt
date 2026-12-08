#include "executor/opencl/cl_event_signals.hpp"
#include "executor/opencl/cl_kernel_arguments.hpp"
#include "executor/opencl/cl_pointer_uses.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"

#include <CL/cl.h>

#include <cstdint>

using av::ClKernelArguments;
using av::clproto::HandleKind;

namespace av {
struct ClKernelArgumentsProbe {
    static std::uint64_t kernel_key(cl_kernel kernel) { return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(kernel)); }
    static ClKernelArguments::Reach &reach(ClKernelArguments &arguments, cl_kernel kernel)
    { return *arguments.widths_.find(kernel_key(kernel)); }
    static std::uint32_t slot(ClKernelArguments &arguments, cl_kernel kernel, std::uint32_t index)
    { return arguments.named_.slot_of((kernel_key(kernel) << 16u) | index); }
    static void newest_is(ClKernelArguments &arguments, cl_kernel kernel, cl_kernel owner, std::uint32_t index)
    { reach(arguments, kernel).newest_ = slot(arguments, owner, index); }
    static void newest_is_no_argument(ClKernelArguments &arguments, cl_kernel kernel) { reach(arguments, kernel).newest_ = 999u; }
    static void older_is_itself(ClKernelArguments &arguments, cl_kernel kernel)
    { arguments.named_.at(reach(arguments, kernel).newest_)->older_ = reach(arguments, kernel).newest_; }
    static void skips_one(ClKernelArguments &arguments, cl_kernel kernel)
    { reach(arguments, kernel).newest_ = arguments.named_.at(reach(arguments, kernel).newest_)->older_; }
    static void newer_is_lost(ClKernelArguments &arguments, cl_kernel kernel, std::uint32_t index)
    { arguments.named_.at(slot(arguments, kernel, index))->newer_ = ClKernelArguments::no_slot; }
    static void miscounted(ClKernelArguments &arguments, void *block)
    { (*arguments.blocks_named_.find(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(block))))++; }
    static void uncounted(ClKernelArguments &arguments, void *block)
    { static_cast<void>(arguments.blocks_named_.erase(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(block)))); }
};
}

namespace {

constexpr std::uint32_t fake_objects = 16u;

struct Driver {
    int memory[fake_objects] = {};
    int samplers[fake_objects] = {};
};

Driver driver;

std::uint32_t slot_of(const void *object) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(object) / 0x10u) % fake_objects; }

cl_mem memory(std::uintptr_t value) { return reinterpret_cast<cl_mem>(value * 0x10u); }
cl_sampler sampler(std::uintptr_t value) { return reinterpret_cast<cl_sampler>(value * 0x10u); }
cl_kernel kernel(std::uintptr_t value) { return reinterpret_cast<cl_kernel>(0x7000u + value * 0x100u); }
void *block(std::uintptr_t value) { return reinterpret_cast<void *>(0x90000u + value * 0x1000u); }

int held(cl_mem object) { return driver.memory[slot_of(object)]; }
int held(cl_sampler object) { return driver.samplers[slot_of(object)]; }

std::uint64_t key(void *named) { return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(named)); }

struct Rig {
    Rig() : blocks(), arguments(blocks), signals(blocks), uses(blocks, signals) { driver = Driver{}; }

    av::FailingBlocks  blocks;
    ClKernelArguments  arguments;
    av::ClEventSignals signals;
    av::ClPointerUses  uses;
};

}

extern "C" {

CL_API_ENTRY cl_int CL_API_CALL clRetainMemObject(cl_mem memobj)
{ driver.memory[slot_of(memobj)]++;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clReleaseMemObject(cl_mem memobj)
{ driver.memory[slot_of(memobj)]--;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clRetainSampler(cl_sampler sampler)
{ driver.samplers[slot_of(sampler)]++;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clReleaseSampler(cl_sampler sampler)
{ driver.samplers[slot_of(sampler)]--;
  return CL_SUCCESS; }

}

TEST(cl_kernel_arguments, a_memory_object_an_argument_names_is_held_until_the_argument_names_another)
{ Rig rig;
  CHECK(rig.arguments.room_for(kernel(1), 0u));
  rig.arguments.name(kernel(1), 0u, HandleKind::mem, memory(1));
  CHECK_EQ(held(memory(1)), 1);
  CHECK_EQ(rig.arguments.named(), 1u);
  CHECK(rig.arguments.room_for(kernel(1), 0u));
  rig.arguments.name(kernel(1), 0u, HandleKind::mem, memory(1));
  CHECK_EQ(held(memory(1)), 1);
  rig.arguments.name(kernel(1), 0u, HandleKind::mem, memory(2));
  CHECK_EQ(held(memory(1)), 0);
  CHECK_EQ(held(memory(2)), 1);
  rig.arguments.name(kernel(1), 0u, HandleKind::mem, nullptr);
  CHECK_EQ(held(memory(2)), 0);
  CHECK_EQ(rig.arguments.named(), 0u);
  CHECK(rig.arguments.invariants_hold()); }

TEST(cl_kernel_arguments, a_sampler_is_held_with_the_sampler_calls_and_nothing_else_is_held_at_all)
{ Rig rig;
  CHECK(rig.arguments.room_for(kernel(1), 2u));
  rig.arguments.name(kernel(1), 2u, HandleKind::sampler, sampler(3));
  CHECK_EQ(held(sampler(3)), 1);
  CHECK_EQ(held(memory(3)), 0);
  rig.arguments.name(kernel(1), 2u, HandleKind::kernel, memory(4));
  CHECK_EQ(held(sampler(3)), 0);
  CHECK_EQ(held(memory(4)), 0);
  CHECK_EQ(rig.arguments.named(), 0u); }

TEST(cl_kernel_arguments, letting_go_of_a_kernel_releases_everything_it_names_and_nothing_another_kernel_names)
{ Rig rig;
  for (cl_uint index = 0u; index < 3u; index++) {
      CHECK(rig.arguments.room_for(kernel(1), index));
      rig.arguments.name(kernel(1), index, HandleKind::mem, memory(1 + index));
  }
  CHECK(rig.arguments.room_for(kernel(2), 0u));
  rig.arguments.name(kernel(2), 0u, HandleKind::mem, memory(1));
  CHECK_EQ(held(memory(1)), 2);
  rig.arguments.forget(kernel(1));
  CHECK_EQ(held(memory(1)), 1);
  CHECK_EQ(held(memory(2)), 0);
  CHECK_EQ(held(memory(3)), 0);
  CHECK_EQ(rig.arguments.named(), 1u);
  rig.arguments.forget(kernel(1));
  CHECK_EQ(held(memory(1)), 1);
  CHECK(rig.arguments.invariants_hold()); }

TEST(cl_kernel_arguments, an_argument_set_without_room_kept_for_it_holds_nothing)
{ Rig rig;
  rig.arguments.name(kernel(1), 0u, HandleKind::mem, memory(1));
  CHECK_EQ(held(memory(1)), 0);
  CHECK_EQ(rig.arguments.named(), 0u); }

TEST(cl_kernel_arguments, a_clone_holds_its_own_reference_on_each_object_its_source_names)
{ Rig rig;
  CHECK(rig.arguments.room_for(kernel(1), 0u));
  rig.arguments.name(kernel(1), 0u, HandleKind::mem, memory(1));
  CHECK(rig.arguments.room_for(kernel(1), 4u));
  rig.arguments.name(kernel(1), 4u, HandleKind::sampler, sampler(2));
  CHECK(rig.arguments.room_for(kernel(1), 5u));
  rig.arguments.name_block(kernel(1), 5u, block(1));
  CHECK(rig.arguments.copy(kernel(1), kernel(2)));
  CHECK_EQ(held(memory(1)), 2);
  CHECK_EQ(held(sampler(2)), 2);
  rig.arguments.forget(kernel(1));
  CHECK_EQ(held(memory(1)), 1);
  CHECK(rig.arguments.names_block(block(1)));
  rig.arguments.forget(kernel(2));
  CHECK_EQ(held(memory(1)), 0);
  CHECK_EQ(held(sampler(2)), 0);
  CHECK(!rig.arguments.names_block(block(1)));
  CHECK(rig.arguments.copy(kernel(3), kernel(4)));
  CHECK(rig.arguments.invariants_hold()); }

TEST(cl_kernel_arguments, a_clone_that_cannot_be_kept_says_so)
{ Rig rig;
  CHECK(rig.arguments.room_for(kernel(1), 0u));
  rig.arguments.name(kernel(1), 0u, HandleKind::mem, memory(1));
  rig.blocks.fail_from(rig.blocks.requests() + 1u);
  for (std::uintptr_t clone = 2u; clone < 400u; clone++)
      if (!rig.arguments.copy(kernel(1), kernel(clone))) {
          CHECK(clone > 2u);
          rig.arguments.forget_all();
          CHECK_EQ(held(memory(1)), 0);
          return;
      }
  CHECK(false); }

TEST(cl_kernel_arguments, a_block_is_named_from_the_argument_that_names_it_until_the_argument_names_another)
{ Rig rig;
  CHECK(!rig.arguments.names_block(block(1)));
  CHECK(!rig.arguments.names_block(nullptr));
  CHECK(rig.arguments.room_for(kernel(1), 1u));
  rig.arguments.name_block(kernel(1), 1u, block(1));
  CHECK(rig.arguments.names_block(block(1)));
  CHECK(!rig.arguments.names_block(block(2)));
  CHECK(!rig.arguments.names_block(nullptr));
  rig.arguments.name_block(kernel(1), 1u, nullptr);
  CHECK(!rig.arguments.names_block(block(1)));
  CHECK(rig.arguments.invariants_hold()); }

TEST(cl_kernel_arguments, the_svm_pointer_list_replaces_the_one_before_it)
{ Rig rig;
  CHECK(rig.arguments.room_for_pointers(kernel(1), 2u));
  rig.arguments.name_pointer(kernel(1), 0u, block(1));
  rig.arguments.name_pointer(kernel(1), 1u, block(2));
  rig.arguments.end_pointers(kernel(1), 2u);
  CHECK(rig.arguments.names_block(block(2)));
  CHECK(rig.arguments.room_for_pointers(kernel(1), 1u));
  rig.arguments.name_pointer(kernel(1), 0u, block(1));
  rig.arguments.end_pointers(kernel(1), 1u);
  CHECK(!rig.arguments.names_block(block(2)));
  CHECK(rig.arguments.names_block(block(1)));
  rig.arguments.name_pointer(kernel(1), ClKernelArguments::most_pointers, block(3));
  CHECK(!rig.arguments.names_block(block(3)));
  rig.arguments.end_pointers(kernel(9), 0u);
  rig.arguments.forget_all();
  CHECK(!rig.arguments.names_block(block(1)));
  CHECK(rig.arguments.invariants_hold()); }

TEST(cl_kernel_arguments, an_index_a_list_or_a_kernel_it_cannot_key_gets_no_room)
{ Rig rig;
  CHECK(!rig.arguments.room_for(kernel(1), ClKernelArguments::most_arguments));
  CHECK(rig.arguments.room_for(nullptr, 0u));
  rig.arguments.name(nullptr, 0u, HandleKind::mem, memory(1));
  CHECK_EQ(held(memory(1)), 0);
  CHECK_EQ(rig.arguments.named(), 0u);
  CHECK(!rig.arguments.room_for(reinterpret_cast<cl_kernel>(std::uintptr_t{1} << 60), 0u));
  CHECK(!rig.arguments.room_for_pointers(kernel(1), ClKernelArguments::most_pointers + 1u));
  CHECK(rig.arguments.room_for_pointers(kernel(1), 0u));
  rig.blocks.fail_from(rig.blocks.requests() + 1u);
  CHECK(!rig.arguments.room_for(kernel(1), 0u));
  CHECK(!rig.arguments.room_for_pointers(kernel(1), 1u));
  CHECK(rig.arguments.invariants_hold()); }

TEST(cl_kernel_arguments, a_launch_uses_every_block_the_kernel_names_and_none_another_kernel_names)
{ Rig rig;
  CHECK(rig.arguments.room_for(kernel(1), 0u));
  rig.arguments.name_block(kernel(1), 0u, block(1));
  CHECK(rig.arguments.room_for(kernel(1), 1u));
  rig.arguments.name(kernel(1), 1u, HandleKind::mem, memory(1));
  CHECK(rig.arguments.room_for_pointers(kernel(1), 1u));
  rig.arguments.name_pointer(kernel(1), 0u, block(2));
  rig.arguments.end_pointers(kernel(1), 1u);
  CHECK(rig.arguments.room_for(kernel(2), 0u));
  rig.arguments.name_block(kernel(2), 0u, block(3));
  CHECK(rig.arguments.invariants_hold());
  CHECK(rig.arguments.stage_launch(kernel(1), rig.uses));
  CHECK(rig.uses.in_use(key(block(1))));
  CHECK(rig.uses.in_use(key(block(2))));
  CHECK(!rig.uses.in_use(key(block(3))));
  CHECK_EQ(rig.uses.count(), 2u);
  rig.uses.abandon(); }

TEST(cl_kernel_arguments, a_launch_of_a_kernel_that_names_no_block_stages_nothing)
{ Rig rig;
  CHECK(rig.arguments.stage_launch(kernel(1), rig.uses));
  CHECK(rig.arguments.room_for(kernel(1), 0u));
  rig.arguments.name(kernel(1), 0u, HandleKind::mem, memory(1));
  CHECK(rig.arguments.stage_launch(kernel(1), rig.uses));
  rig.arguments.name_block(kernel(1), 0u, block(1));
  rig.arguments.name_block(kernel(1), 0u, nullptr);
  CHECK(rig.arguments.invariants_hold());
  CHECK(rig.arguments.stage_launch(kernel(1), rig.uses));
  CHECK(!rig.uses.staged()); }

TEST(cl_kernel_arguments, the_blocks_a_kernel_names_are_counted_through_every_change)
{ Rig rig;
  CHECK(rig.arguments.room_for(kernel(1), 0u));
  rig.arguments.name_block(kernel(1), 0u, block(1));
  rig.arguments.name_block(kernel(1), 0u, block(2));
  CHECK(rig.arguments.invariants_hold());
  CHECK(rig.arguments.room_for_pointers(kernel(1), 2u));
  rig.arguments.name_pointer(kernel(1), 0u, block(3));
  rig.arguments.name_pointer(kernel(1), 1u, block(4));
  rig.arguments.end_pointers(kernel(1), 2u);
  CHECK(rig.arguments.invariants_hold());
  rig.arguments.end_pointers(kernel(1), 1u);
  CHECK(rig.arguments.invariants_hold());
  CHECK(rig.arguments.copy(kernel(1), kernel(2)));
  CHECK(rig.arguments.invariants_hold());
  CHECK(rig.arguments.stage_launch(kernel(2), rig.uses));
  CHECK_EQ(rig.uses.count(), 2u);
  rig.uses.abandon();
  rig.arguments.forget(kernel(1));
  CHECK(rig.arguments.invariants_hold());
  CHECK(rig.arguments.stage_launch(kernel(1), rig.uses));
  CHECK_EQ(rig.uses.count(), 0u); }

TEST(cl_kernel_arguments, a_launch_with_no_room_for_its_uses_says_so)
{ Rig rig;
  CHECK(rig.arguments.room_for(kernel(1), 0u));
  rig.arguments.name_block(kernel(1), 0u, block(1));
  rig.blocks.fail_from(rig.blocks.requests() + 1u);
  CHECK(!rig.arguments.stage_launch(kernel(1), rig.uses));
  rig.uses.abandon();
  CHECK_EQ(rig.uses.count(), 0u); }

TEST(cl_kernel_arguments, a_block_is_named_while_any_argument_of_any_kernel_names_it)
{ Rig rig;
  CHECK(rig.arguments.room_for(kernel(1), 0u));
  CHECK(rig.arguments.room_for(kernel(1), 1u));
  CHECK(rig.arguments.room_for(kernel(2), 0u));
  rig.arguments.name_block(kernel(1), 0u, block(1));
  rig.arguments.name_block(kernel(1), 1u, block(1));
  rig.arguments.name_block(kernel(2), 0u, block(1));
  CHECK(rig.arguments.invariants_hold());
  rig.arguments.name_block(kernel(1), 0u, block(1));
  rig.arguments.name_block(kernel(1), 1u, nullptr);
  CHECK(rig.arguments.names_block(block(1)));
  rig.arguments.forget(kernel(2));
  CHECK(rig.arguments.names_block(block(1)));
  rig.arguments.name(kernel(1), 0u, HandleKind::mem, memory(1));
  CHECK(!rig.arguments.names_block(block(1)));
  CHECK(rig.arguments.invariants_hold());
  CHECK(rig.arguments.stage_launch(kernel(1), rig.uses));
  CHECK(!rig.uses.staged());
  rig.arguments.forget_all(); }

TEST(cl_kernel_arguments, a_launch_stages_one_use_for_each_argument_naming_a_block_whatever_order_they_were_named_in)
{ Rig rig;
  for (cl_uint index = 0u; index < 4u; index++) CHECK(rig.arguments.room_for(kernel(1), index));
  rig.arguments.name_block(kernel(1), 2u, block(2));
  rig.arguments.name_block(kernel(1), 0u, block(0));
  rig.arguments.name_block(kernel(1), 3u, block(3));
  rig.arguments.name_block(kernel(1), 1u, block(1));
  rig.arguments.name_block(kernel(1), 0u, nullptr);
  rig.arguments.name_block(kernel(1), 3u, nullptr);
  rig.arguments.name_block(kernel(1), 1u, nullptr);
  rig.arguments.name_block(kernel(1), 3u, block(3));
  CHECK(rig.arguments.invariants_hold());
  CHECK(rig.arguments.stage_launch(kernel(1), rig.uses));
  CHECK_EQ(rig.uses.count(), 2u);
  CHECK(rig.uses.in_use(key(block(2))));
  CHECK(rig.uses.in_use(key(block(3))));
  rig.uses.abandon(); }

TEST(cl_kernel_arguments, the_invariant_catches_a_chain_or_a_count_that_is_not_what_the_arguments_name)
{ const auto broken = [](void (*corrupt)(ClKernelArguments &)) {
      Rig rig;
      for (cl_uint index = 0u; index < 3u; index++) CHECK(rig.arguments.room_for(kernel(1), index));
      CHECK(rig.arguments.room_for(kernel(2), 0u));
      rig.arguments.name_block(kernel(1), 0u, block(1));
      rig.arguments.name_block(kernel(1), 1u, block(2));
      rig.arguments.name(kernel(1), 2u, HandleKind::mem, memory(1));
      rig.arguments.name_block(kernel(2), 0u, block(1));
      CHECK(rig.arguments.invariants_hold());
      corrupt(rig.arguments);
      const bool holds = rig.arguments.invariants_hold();
      rig.arguments.forget_all();
      return holds;
  };
  using Probe = av::ClKernelArgumentsProbe;
  CHECK(!broken([](ClKernelArguments &arguments) { Probe::newest_is(arguments, kernel(1), kernel(1), 2u); }));
  CHECK(!broken([](ClKernelArguments &arguments) { Probe::newest_is(arguments, kernel(1), kernel(2), 0u); }));
  CHECK(!broken([](ClKernelArguments &arguments) { Probe::newest_is_no_argument(arguments, kernel(1)); }));
  CHECK(!broken([](ClKernelArguments &arguments) { Probe::older_is_itself(arguments, kernel(1)); }));
  CHECK(!broken([](ClKernelArguments &arguments) { Probe::skips_one(arguments, kernel(1)); }));
  CHECK(!broken([](ClKernelArguments &arguments) { Probe::newer_is_lost(arguments, kernel(1), 0u); }));
  CHECK(!broken([](ClKernelArguments &arguments) { Probe::miscounted(arguments, block(1)); }));
  CHECK(!broken([](ClKernelArguments &arguments) { Probe::uncounted(arguments, block(2)); })); }
