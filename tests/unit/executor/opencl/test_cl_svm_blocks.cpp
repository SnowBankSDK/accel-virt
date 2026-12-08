#include "executor/opencl/cl_event_signals.hpp"
#include "executor/opencl/cl_kernel_arguments.hpp"
#include "executor/opencl/cl_pointer_uses.hpp"
#include "executor/opencl/cl_svm_blocks.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"

#include <CL/cl.h>

#include <cstdint>

using av::ClKernelArguments;
using av::ClPointerUses;
using av::ClSvmBlocks;

namespace av {
struct ClSvmBlocksProbe {
    static std::uint32_t slot(const ClSvmBlocks &kept, void *block)
    { return kept.blocks_.slot_of(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(block))); }
    static void newest_is(ClSvmBlocks &kept, void *block) { kept.newest_ = slot(kept, block); }
    static void newest_is_no_block(ClSvmBlocks &kept) { kept.newest_ = 999u; }
    static void miscounted(ClSvmBlocks &kept) { kept.let_go_++; }
    static void older_is_itself(ClSvmBlocks &kept) { kept.blocks_.at(kept.newest_)->older_ = kept.newest_; }
    static void newer_is_lost(ClSvmBlocks &kept, void *block) { kept.blocks_.at(slot(kept, block))->newer_ = ClSvmBlocks::no_slot; }
    static void unmarked(ClSvmBlocks &kept, void *block) { kept.blocks_.at(slot(kept, block))->let_go_ = false; }
};
}

namespace {

constexpr std::uint32_t fake_contexts = 8u;

struct Driver {
    int        references[fake_contexts] = {};
    cl_int     retain_error = CL_SUCCESS;
    int        frees = 0;
    cl_context freed_through = nullptr;
    void      *freed = nullptr;
    int        references_at_free = 0;
    cl_int     event_status = CL_QUEUED;
};

Driver driver;

std::uint32_t slot_of(cl_context context)
{
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(context) / 0x10u) % fake_contexts;
}

cl_context context(std::uintptr_t value) { return reinterpret_cast<cl_context>(value * 0x10u); }
void      *block(std::uintptr_t value) { return reinterpret_cast<void *>(0x90000u + value * 0x1000u); }
cl_kernel  kernel(std::uintptr_t value) { return reinterpret_cast<cl_kernel>(0x7000u + value * 0x100u); }
int        references(cl_context named) { return driver.references[slot_of(named)]; }
cl_event   command(std::uintptr_t value) { return reinterpret_cast<cl_event>(0x5000u + value * 0x10u); }
std::uint64_t key(void *named) { return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(named)); }

void *unheld(const ClSvmBlocks &kept)
{
    void *found = nullptr;
    kept.for_each_let_go([&kept, &found](void *block) {
        if (found == nullptr && !kept.held(block)) found = block;
    });
    return found;
}

struct Rig {
    Rig() : blocks(), arguments(blocks), signals(blocks), uses(blocks, signals), kept(blocks, arguments, uses)
    { driver = Driver{}; }

    void name(void *named)
    { CHECK(arguments.room_for(kernel(1), 0u));
      arguments.name_block(kernel(1), 0u, named); }

    av::FailingBlocks blocks;
    ClKernelArguments   arguments;
    av::ClEventSignals  signals;
    ClPointerUses       uses;
    ClSvmBlocks         kept;
};

}

extern "C" {

CL_API_ENTRY cl_int CL_API_CALL clRetainContext(cl_context named)
{ if (driver.retain_error != CL_SUCCESS) return driver.retain_error;
  driver.references[slot_of(named)]++;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clReleaseContext(cl_context named)
{ driver.references[slot_of(named)]--;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clRetainEvent(cl_event) { return CL_SUCCESS; }
CL_API_ENTRY cl_int CL_API_CALL clReleaseEvent(cl_event) { return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clGetEventInfo(cl_event, cl_event_info, size_t, void *value, size_t *)
{ *static_cast<cl_int *>(value) = driver.event_status;
  return CL_SUCCESS; }

CL_API_ENTRY void CL_API_CALL clSVMFree(cl_context named, void *svm_pointer)
{ driver.frees++;
  driver.freed_through = named;
  driver.freed = svm_pointer;
  driver.references_at_free = driver.references[slot_of(named)]; }

}

TEST(cl_svm_blocks, a_block_holds_its_context_until_it_is_freed_through_it)
{ Rig rig;
  CHECK_STATUS(rig.kept.make_room(), av::Status::ok);
  CHECK(rig.kept.keep(context(1), block(1)));
  CHECK_EQ(references(context(1)), 1);
  CHECK_EQ(rig.kept.count(), 1u);
  CHECK(rig.kept.invariants_hold());
  CHECK(rig.kept.let_go(block(1)));
  CHECK_EQ(driver.frees, 0);
  rig.kept.free(block(1));
  CHECK_EQ(driver.frees, 1);
  CHECK(driver.freed_through == context(1));
  CHECK(driver.freed == block(1));
  CHECK_EQ(driver.references_at_free, 1);
  CHECK_EQ(references(context(1)), 0);
  CHECK_EQ(rig.kept.count(), 0u);
  CHECK(rig.kept.invariants_hold()); }

TEST(cl_svm_blocks, each_block_is_freed_through_its_own_context_of_several)
{ Rig rig;
  CHECK(rig.kept.keep(context(1), block(1)));
  CHECK(rig.kept.keep(context(2), block(2)));
  CHECK(rig.kept.keep(context(2), block(3)));
  CHECK_EQ(references(context(2)), 2);
  rig.kept.free(block(2));
  CHECK(driver.freed_through == context(2));
  CHECK_EQ(references(context(2)), 1);
  rig.kept.free(block(1));
  CHECK(driver.freed_through == context(1));
  CHECK_EQ(references(context(1)), 0);
  CHECK_EQ(references(context(2)), 1); }

TEST(cl_svm_blocks, a_block_with_no_context_none_at_all_or_one_already_kept_is_refused_and_holds_nothing)
{ Rig rig;
  CHECK(!rig.kept.keep(nullptr, block(1)));
  CHECK(!rig.kept.keep(context(1), nullptr));
  CHECK_EQ(references(context(1)), 0);
  CHECK(rig.kept.keep(context(1), block(1)));
  CHECK(!rig.kept.keep(context(2), block(1)));
  CHECK_EQ(references(context(2)), 0);
  rig.kept.free(block(1));
  CHECK(driver.freed_through == context(1));
  CHECK_EQ(rig.kept.count(), 0u); }

TEST(cl_svm_blocks, a_context_the_driver_will_not_retain_keeps_no_block)
{ Rig rig;
  driver.retain_error = CL_INVALID_CONTEXT;
  CHECK(!rig.kept.keep(context(1), block(1)));
  CHECK_EQ(rig.kept.count(), 0u);
  CHECK_EQ(references(context(1)), 0); }

TEST(cl_svm_blocks, a_block_that_cannot_be_recorded_gives_its_context_reference_back)
{ Rig rig;
  rig.blocks.fail_from(rig.blocks.requests() + 1u);
  CHECK(rig.kept.make_room() != av::Status::ok);
  CHECK(!rig.kept.keep(context(1), block(1)));
  CHECK_EQ(references(context(1)), 0);
  CHECK_EQ(rig.kept.count(), 0u); }

TEST(cl_svm_blocks, a_block_an_argument_names_is_held_back_from_the_guest_s_free_until_nothing_names_it)
{ Rig rig;
  CHECK(rig.kept.keep(context(1), block(1)));
  CHECK(rig.kept.keep(context(1), block(2)));
  rig.name(block(1));
  CHECK(!rig.kept.let_go(block(1)));
  CHECK_EQ(rig.kept.held_back(), 1u);
  CHECK(unheld(rig.kept) == nullptr);
  rig.arguments.name_block(kernel(1), 0u, block(2));
  CHECK(unheld(rig.kept) == block(1));
  rig.kept.free(unheld(rig.kept));
  CHECK(driver.freed == block(1));
  CHECK(driver.freed_through == context(1));
  CHECK(unheld(rig.kept) == nullptr);
  CHECK_EQ(rig.kept.held_back(), 0u);
  CHECK_EQ(rig.kept.count(), 1u); }

TEST(cl_svm_blocks, a_free_the_guest_names_for_a_block_never_kept_frees_nothing)
{ Rig rig;
  CHECK(!rig.kept.let_go(block(4)));
  rig.kept.free(block(4));
  CHECK_EQ(driver.frees, 0);
  CHECK(rig.kept.any() == nullptr);
  CHECK(unheld(rig.kept) == nullptr); }

TEST(cl_svm_blocks, every_block_is_reached_by_any_whether_or_not_the_guest_freed_it)
{ Rig rig;
  CHECK(rig.kept.keep(context(1), block(1)));
  CHECK(rig.kept.keep(context(2), block(2)));
  rig.name(block(2));
  CHECK(!rig.kept.let_go(block(2)));
  int freed = 0;
  for (void *left = rig.kept.any(); left != nullptr; left = rig.kept.any()) {
      rig.kept.free(left);
      freed++;
  }
  CHECK_EQ(freed, 2);
  CHECK_EQ(driver.frees, 2);
  CHECK_EQ(references(context(1)), 0);
  CHECK_EQ(references(context(2)), 0);
  CHECK(rig.kept.invariants_hold()); }

TEST(cl_svm_blocks, a_block_a_command_still_to_run_reached_is_held_back_until_it_has_run)
{ Rig rig;
  CHECK(rig.kept.keep(context(1), block(1)));
  CHECK(rig.uses.stage(key(block(1)), nullptr));
  rig.uses.commit(command(1));
  CHECK(!rig.kept.let_go(block(1)));
  CHECK_EQ(rig.kept.held_back(), 1u);
  CHECK(rig.kept.held(block(1)));
  CHECK(unheld(rig.kept) == nullptr);
  rig.uses.settle();
  CHECK(unheld(rig.kept) == nullptr);
  driver.event_status = CL_COMPLETE;
  rig.uses.settle();
  CHECK(!rig.kept.held(block(1)));
  CHECK(unheld(rig.kept) == block(1));
  rig.kept.free(unheld(rig.kept));
  CHECK(driver.freed == block(1));
  CHECK(rig.kept.invariants_hold()); }

TEST(cl_svm_blocks, a_block_an_argument_names_is_held_by_the_argument_and_then_by_the_work)
{ Rig rig;
  CHECK(rig.kept.keep(context(1), block(1)));
  rig.name(block(1));
  CHECK(rig.uses.stage(key(block(1)), nullptr));
  rig.uses.commit(command(1));
  CHECK(!rig.kept.let_go(block(1)));
  rig.arguments.forget(kernel(1));
  CHECK(rig.kept.held(block(1)));
  CHECK(unheld(rig.kept) == nullptr);
  driver.event_status = CL_COMPLETE;
  rig.uses.settle();
  CHECK(unheld(rig.kept) == block(1)); }

TEST(cl_svm_blocks, a_use_of_another_block_holds_nothing_back)
{ Rig rig;
  CHECK(rig.kept.keep(context(1), block(1)));
  CHECK(rig.uses.stage(key(block(2)), nullptr));
  rig.uses.commit(command(1));
  CHECK(rig.kept.let_go(block(1)));
  CHECK(!rig.kept.held(block(1))); }

TEST(cl_svm_blocks, only_the_blocks_let_go_of_are_visited_newest_first_and_each_may_be_freed_as_it_is_visited)
{ Rig rig;
  for (std::uintptr_t made = 1u; made <= 5u; made++) {
      CHECK_STATUS(rig.kept.make_room(), av::Status::ok);
      CHECK(rig.kept.keep(context(1), block(made)));
  }
  CHECK(rig.uses.stage(key(block(3)), nullptr));
  rig.uses.commit(command(1));
  CHECK(rig.kept.let_go(block(1)));
  CHECK(!rig.kept.let_go(block(3)));
  CHECK(rig.kept.let_go(block(5)));
  CHECK(rig.kept.let_go(block(5)));
  CHECK_EQ(rig.kept.held_back(), 3u);
  CHECK(rig.kept.invariants_hold());
  void         *seen[4] = {};
  std::uint32_t visits = 0u;
  rig.kept.for_each_let_go([&rig, &seen, &visits](void *block_let_go) {
      seen[visits++ & 3u] = block_let_go;
      if (!rig.kept.held(block_let_go)) rig.kept.free(block_let_go);
  });
  CHECK_EQ(visits, 3u);
  CHECK(seen[0] == block(5));
  CHECK(seen[1] == block(3));
  CHECK(seen[2] == block(1));
  CHECK_EQ(driver.frees, 2);
  CHECK_EQ(rig.kept.held_back(), 1u);
  CHECK_EQ(rig.kept.count(), 3u);
  CHECK(rig.kept.invariants_hold());
  rig.kept.free(block(2));
  CHECK(rig.kept.invariants_hold());
  CHECK(rig.kept.let_go(block(4)));
  rig.kept.free(block(4));
  CHECK(rig.kept.invariants_hold());
  driver.event_status = CL_COMPLETE;
  rig.uses.settle();
  CHECK(unheld(rig.kept) == block(3));
  rig.kept.free(block(3));
  CHECK_EQ(rig.kept.held_back(), 0u);
  CHECK(unheld(rig.kept) == nullptr);
  CHECK(rig.kept.invariants_hold()); }

TEST(cl_svm_blocks, the_invariant_catches_a_chain_of_blocks_let_go_of_that_is_not_the_blocks_let_go_of)
{ const auto broken = [](void (*corrupt)(ClSvmBlocks &)) {
      Rig rig;
      for (std::uintptr_t made = 1u; made <= 3u; made++) CHECK(rig.kept.keep(context(1), block(made)));
      CHECK(rig.kept.let_go(block(1)));
      CHECK(rig.kept.let_go(block(2)));
      CHECK(rig.kept.invariants_hold());
      corrupt(rig.kept);
      return rig.kept.invariants_hold();
  };
  CHECK(!broken([](ClSvmBlocks &kept) { av::ClSvmBlocksProbe::newest_is(kept, block(3)); }));
  CHECK(!broken([](ClSvmBlocks &kept) { av::ClSvmBlocksProbe::newest_is(kept, block(1)); }));
  CHECK(!broken(av::ClSvmBlocksProbe::newest_is_no_block));
  CHECK(!broken(av::ClSvmBlocksProbe::miscounted));
  CHECK(!broken(av::ClSvmBlocksProbe::older_is_itself));
  CHECK(!broken([](ClSvmBlocks &kept) { av::ClSvmBlocksProbe::newer_is_lost(kept, block(1)); }));
  CHECK(!broken([](ClSvmBlocks &kept) { av::ClSvmBlocksProbe::unmarked(kept, block(1)); })); }
