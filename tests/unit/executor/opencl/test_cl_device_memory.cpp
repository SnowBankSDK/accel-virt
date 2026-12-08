#include "core/support/object_storage.hpp"
#include "executor/opencl/cl_device_memory.hpp"
#include "executor/opencl/cl_freed_memory.hpp"
#include "executor/host_ram_ledger.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/executor/stalling_ledger.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"

#include <CL/cl.h>

#include <cstdint>
#include <cstdlib>
#include <pthread.h>

using av::ClDeviceMemory;
using av::VramLedger;

namespace {

constexpr std::uint64_t gib = 1ull << 30;

cl_mem handle(std::uintptr_t value) { return reinterpret_cast<cl_mem>(value); }

const void *address(std::uintptr_t value) { return reinterpret_cast<const void *>(value); }

constexpr std::uint32_t most_destructors = 16u;

struct Destructors {
    cl_mem memory[most_destructors] = {};
    void(CL_CALLBACK *notify[most_destructors])(cl_mem, void *) = {};
    void         *user_data[most_destructors] = {};
    std::uint32_t count = 0u;
    cl_int        answer = CL_SUCCESS;
};

Destructors destructors;

void freed_by_the_driver(cl_mem memory)
{
    for (std::uint32_t index = 0u; index < destructors.count; index++) {
        if (destructors.memory[index] != memory || destructors.notify[index] == nullptr) continue;
        destructors.notify[index](memory, destructors.user_data[index]);
        destructors.notify[index] = nullptr;
    }
}

void the_driver_frees_everything()
{
    for (std::uint32_t index = 0u; index < destructors.count; index++) freed_by_the_driver(destructors.memory[index]);
}

void *freed_on_a_driver_thread(void *memory)
{
    freed_by_the_driver(static_cast<cl_mem>(memory));
    return nullptr;
}

// What an owner keeps for the driver past its own end is freed when the process ends; these blocks end with the test,
// after the driver's late callbacks have run into them.
class OutlivingBlocks final : public av::BlockSource {
public:
    OutlivingBlocks() : blocks_(), live_(0u) {}
    ~OutlivingBlocks()
    {
        for (std::uint32_t at = 0u; at < live_; at++) std::free(blocks_[at]);
    }

    void *allocate(size_t bytes, av::Pool) override
    {
        void *const block = live_ < most_blocks ? std::malloc(bytes) : nullptr;
        if (block != nullptr) blocks_[live_++] = block;
        return block;
    }
    void release(void *block) override
    {
        for (std::uint32_t at = 0u; at < live_; at++)
            if (blocks_[at] == block) blocks_[at] = blocks_[--live_];
        std::free(block);
    }
    void require_irql_at_most(av::Irql, const char *) override {}

    std::uint32_t live() const { return live_; }

private:
    static constexpr std::uint32_t most_blocks = 16u;

    void         *blocks_[most_blocks];
    std::uint32_t live_;
};

// A test ends as a context does: the driver frees what is left and runs the callbacks of what it frees, so no record is
// still lent to it when the owner goes.
struct Rig {
    Rig() : blocks(), ledger(), memory(blocks)
    { destructors = Destructors{};
      ledger.learn(16 * gib);
      memory.bind(&ledger, nullptr); }
    ~Rig() { the_driver_frees_everything(); }
    Rig(const Rig &) = delete;
    Rig &operator=(const Rig &) = delete;

    av::FailingBlocks blocks;
    VramLedger        ledger;
    ClDeviceMemory    memory;
};

}

extern "C" CL_API_ENTRY cl_int CL_API_CALL clSetMemObjectDestructorCallback(cl_mem memobj,
                                                                             void(CL_CALLBACK *pfn_notify)(cl_mem, void *),
                                                                             void *user_data)
{ if (destructors.answer != CL_SUCCESS) return destructors.answer;
  if (destructors.count == most_destructors) return CL_OUT_OF_HOST_MEMORY;
  destructors.memory[destructors.count] = memobj;
  destructors.notify[destructors.count] = pfn_notify;
  destructors.user_data[destructors.count] = user_data;
  destructors.count++;
  return CL_SUCCESS; }

namespace {

struct Staging {
    cl_mem_flags    flags = 0u;
    std::size_t     size = 0u;
    cl_image_format format = {};
    cl_image_desc   desc = {};
    void         *host = nullptr;
    cl_context    context = nullptr;
    cl_int        answer = CL_SUCCESS;
    bool          made_nothing = false;
    std::uint32_t made = 0u;
    std::uint32_t released = 0u;
};

Staging staging;

}

extern "C" CL_API_ENTRY cl_mem CL_API_CALL clCreateBuffer(cl_context context, cl_mem_flags flags, size_t size,
                                                           void *host_ptr, cl_int *errcode_ret)
{ staging.context = context;
  staging.flags = flags;
  staging.size = size;
  staging.host = host_ptr;
  if (errcode_ret != nullptr) *errcode_ret = staging.answer;
  if (staging.answer != CL_SUCCESS || staging.made_nothing) return nullptr;
  staging.made++;
  return handle(0x100u + 0x10u * staging.made); }

extern "C" CL_API_ENTRY cl_mem CL_API_CALL clCreateImage(cl_context context, cl_mem_flags flags,
                                                          const cl_image_format *format, const cl_image_desc *desc,
                                                          void *host_ptr, cl_int *errcode_ret)
{ staging.context = context;
  staging.flags = flags;
  staging.format = *format;
  staging.desc = *desc;
  staging.host = host_ptr;
  if (errcode_ret != nullptr) *errcode_ret = staging.answer;
  if (staging.answer != CL_SUCCESS || staging.made_nothing) return nullptr;
  staging.made++;
  return handle(0x800u + 0x10u * staging.made); }

extern "C" CL_API_ENTRY cl_int CL_API_CALL clReleaseMemObject(cl_mem)
{ staging.released++;
  return CL_SUCCESS; }

TEST(cl_device_memory, a_claim_that_fits_is_held_until_the_driver_frees_its_object)
{ Rig rig;
  std::uint64_t claimed = 0u;
  CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, 4 * gib, claimed), CL_SUCCESS);
  CHECK_EQ(claimed, 4 * gib);
  CHECK(rig.memory.keep(handle(0x10), claimed));
  CHECK_EQ(rig.memory.held(), 4 * gib);
  CHECK_EQ(rig.ledger.used(), 4 * gib);
  CHECK_EQ(rig.memory.objects(), 1u);
  CHECK(rig.memory.invariants_hold());
  freed_by_the_driver(handle(0x10));
  CHECK_EQ(rig.ledger.used(), 0u);
  CHECK_EQ(rig.memory.objects(), 0u);
  CHECK(rig.memory.invariants_hold()); }

TEST(cl_device_memory, a_driver_that_refuses_the_destructor_callback_gets_the_object_refused_and_the_claim_back)
{ Rig rig;
  std::uint64_t claimed = 0u;
  CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, 2 * gib, claimed), CL_SUCCESS);
  destructors.answer = CL_INVALID_MEM_OBJECT;
  CHECK(!rig.memory.keep(handle(0x10), claimed));
  CHECK_EQ(rig.ledger.used(), 0u);
  CHECK_EQ(rig.memory.objects(), 0u);
  CHECK(rig.memory.invariants_hold()); }

TEST(cl_device_memory, what_the_driver_frees_is_told_to_the_shared_total_by_its_reach)
{ Rig rig;
  av::ClFreedMemory freed;
  rig.memory.share(&freed);
  std::uint64_t claimed = 0u;
  CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, 3u << 20, claimed), CL_SUCCESS);
  CHECK(rig.memory.keep(handle(0x10), claimed));
  CHECK_EQ(freed.total(), 0u);
  freed_by_the_driver(handle(0x10));
  CHECK_EQ(freed.total(), 8u << 20);
  rig.memory.destroyed(1u << 20);
  CHECK_EQ(freed.total(), 10u << 20); }

TEST(cl_device_memory, a_claim_past_the_cap_fails_with_the_allocation_failure_and_holds_nothing)
{ Rig rig;
  std::uint64_t claimed = 7u;
  CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, 15 * gib, claimed), CL_MEM_OBJECT_ALLOCATION_FAILURE);
  CHECK_EQ(claimed, 0u);
  CHECK_EQ(rig.ledger.used(), 0u);
  CHECK_EQ(rig.ledger.refusals(), 1u); }

TEST(cl_device_memory, memory_the_host_keeps_in_ram_is_not_counted_but_a_copy_into_the_card_is)
{ Rig rig;
  std::uint64_t claimed = 7u;
  CHECK_EQ(rig.memory.claim(CL_MEM_USE_HOST_PTR, 20 * gib, claimed), CL_SUCCESS);
  CHECK_EQ(claimed, 0u);
  CHECK_EQ(rig.memory.claim(CL_MEM_ALLOC_HOST_PTR, 20 * gib, claimed), CL_SUCCESS);
  CHECK_EQ(claimed, 0u);
  CHECK_EQ(rig.memory.claim(CL_MEM_COPY_HOST_PTR, gib, claimed), CL_SUCCESS);
  CHECK_EQ(claimed, gib);
  CHECK(rig.memory.keep(handle(0x20), claimed));
  CHECK(rig.memory.keep(handle(0x30), 0u));
  CHECK_EQ(rig.memory.objects(), 1u); }

TEST(cl_device_memory, a_zero_byte_claim_takes_nothing)
{ Rig rig;
  std::uint64_t claimed = 7u;
  CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, 0u, claimed), CL_SUCCESS);
  CHECK_EQ(claimed, 0u); }

TEST(cl_device_memory, a_failed_host_create_gives_the_claim_back)
{ Rig rig;
  std::uint64_t claimed = 0u;
  CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, 3 * gib, claimed), CL_SUCCESS);
  rig.memory.unclaim(claimed);
  CHECK_EQ(rig.ledger.used(), 0u); }

TEST(cl_device_memory, an_object_that_cannot_be_recorded_returns_its_claim)
{ Rig rig;
  std::uint64_t claimed = 0u;
  CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, gib, claimed), CL_SUCCESS);
  rig.blocks.fail_from(rig.blocks.requests() + 1u);
  CHECK(!rig.memory.keep(handle(0x40), claimed));
  CHECK_EQ(rig.ledger.used(), 0u);
  CHECK(rig.memory.invariants_hold()); }

TEST(cl_device_memory, forgetting_an_unknown_svm_block_changes_nothing)
{ Rig rig;
  std::uint64_t claimed = 0u;
  CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, gib, claimed), CL_SUCCESS);
  CHECK(rig.memory.keep_svm(address(0x50), claimed));
  CHECK_EQ(rig.memory.objects(), 1u);
  CHECK_EQ(rig.memory.forget_svm(address(0x60)), 0u);
  CHECK_EQ(rig.memory.forget_svm(address(0x50)), gib);
  CHECK_EQ(rig.memory.forget_svm(address(0x50)), 0u);
  CHECK_EQ(rig.ledger.used(), 0u);
  CHECK_EQ(destructors.count, 0u); }

TEST(cl_device_memory, an_svm_block_at_an_address_still_recorded_replaces_its_stale_claim)
{ Rig rig;
  std::uint64_t first = 0u;
  std::uint64_t second = 0u;
  CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, gib, first), CL_SUCCESS);
  CHECK(rig.memory.keep_svm(address(0x50), first));
  CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, 2 * gib, second), CL_SUCCESS);
  CHECK(rig.memory.keep_svm(address(0x50), second));
  CHECK_EQ(rig.ledger.used(), 2 * gib);
  CHECK(rig.memory.invariants_hold()); }

TEST(cl_device_memory, an_svm_block_that_cannot_be_recorded_returns_its_claim)
{ Rig rig;
  std::uint64_t claimed = 0u;
  CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, gib, claimed), CL_SUCCESS);
  rig.blocks.fail_from(rig.blocks.requests() + 1u);
  CHECK(!rig.memory.keep_svm(address(0x70), claimed));
  CHECK_EQ(rig.ledger.used(), 0u);
  CHECK(rig.memory.keep_svm(address(0x80), 0u));
  CHECK(rig.memory.invariants_hold()); }

TEST(cl_device_memory, a_record_the_driver_still_holds_serves_no_other_object_and_its_late_callback_gives_back_nothing)
{ Rig rig;
  std::uint64_t claimed = 0u;
  CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, 2 * gib, claimed), CL_SUCCESS);
  CHECK(rig.memory.keep(handle(0x10), claimed));
  CHECK_EQ(rig.memory.clear(), 2 * gib);
  CHECK_EQ(rig.ledger.used(), 0u);
  CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, 3 * gib, claimed), CL_SUCCESS);
  CHECK(rig.memory.keep(handle(0x20), claimed));
  freed_by_the_driver(handle(0x10));
  CHECK_EQ(rig.ledger.used(), 3 * gib);
  CHECK_EQ(rig.memory.objects(), 1u);
  CHECK(rig.memory.invariants_hold());
  freed_by_the_driver(handle(0x20));
  CHECK_EQ(rig.ledger.used(), 0u);
  CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, gib, claimed), CL_SUCCESS);
  CHECK(rig.memory.keep(handle(0x30), claimed));
  CHECK(rig.memory.invariants_hold()); }

TEST(cl_device_memory, an_abandoned_session_keeps_what_it_held_charged_and_its_late_callbacks_give_back_nothing)
{ Rig rig;
  std::uint64_t claimed = 0u;
  CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, 2 * gib, claimed), CL_SUCCESS);
  CHECK(rig.memory.keep(handle(0x10), claimed));
  rig.memory.abandon();
  CHECK_EQ(rig.memory.held(), 0u);
  CHECK_EQ(rig.memory.objects(), 0u);
  CHECK(rig.memory.invariants_hold());
  freed_by_the_driver(handle(0x10));
  CHECK_EQ(rig.ledger.used(), 2 * gib); }

TEST(cl_device_memory, clearing_returns_every_object_the_guest_never_released)
{ Rig rig;
  for (std::uintptr_t key = 1u; key <= 5u; key++) {
      std::uint64_t claimed = 0u;
      CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, gib, claimed), CL_SUCCESS);
      CHECK(rig.memory.keep(handle(key * 16u), claimed));
  }
  CHECK_EQ(rig.ledger.used(), 5 * gib);
  CHECK_EQ(rig.memory.clear(), 5 * gib);
  CHECK_EQ(rig.ledger.used(), 0u);
  CHECK_EQ(rig.memory.objects(), 0u); }

TEST(cl_device_memory, with_no_ledger_bound_nothing_is_ever_refused)
{ av::FailingBlocks blocks;
  ClDeviceMemory memory(blocks);
  std::uint64_t claimed = 7u;
  CHECK_EQ(memory.claim(CL_MEM_READ_WRITE, 1000 * gib, claimed), CL_SUCCESS);
  CHECK_EQ(claimed, 0u);
  CHECK_EQ(memory.cap(), UINT64_MAX); }

namespace {

struct HostRig {
    HostRig() : host(), rig()
    { host.budget(8 * gib);
      rig.memory.bind(&rig.ledger, &host); }

    av::HostRamLedger host;
    Rig               rig;
};

}

TEST(cl_device_memory_host_ram, memory_the_driver_keeps_in_ram_is_counted_against_the_vms_host_ram_and_not_the_card)
{ HostRig fixture;
  std::uint64_t claimed = 0u;
  CHECK_EQ(fixture.rig.memory.claim(CL_MEM_ALLOC_HOST_PTR, 5 * gib, claimed), CL_SUCCESS);
  CHECK(claimed != 0u);
  CHECK(fixture.rig.memory.keep(handle(0x40), claimed));
  CHECK_EQ(fixture.host.used(), 5 * gib);
  CHECK_EQ(fixture.rig.ledger.used(), 0u);
  CHECK_EQ(fixture.rig.memory.host_held(), 5 * gib);
  CHECK_EQ(fixture.rig.memory.held(), 0u);
  CHECK(fixture.rig.memory.invariants_hold());
  freed_by_the_driver(handle(0x40));
  CHECK_EQ(fixture.host.used(), 0u);
  CHECK(fixture.rig.memory.invariants_hold()); }

TEST(cl_device_memory_host_ram, a_host_claim_past_the_budget_is_out_of_host_memory_and_holds_nothing)
{ HostRig fixture;
  std::uint64_t claimed = 7u;
  CHECK_EQ(fixture.rig.memory.claim(CL_MEM_USE_HOST_PTR, 5 * gib, claimed), CL_SUCCESS);
  CHECK(fixture.rig.memory.keep(handle(0x40), claimed));
  claimed = 7u;
  CHECK_EQ(fixture.rig.memory.claim(CL_MEM_ALLOC_HOST_PTR, 4 * gib, claimed), CL_OUT_OF_HOST_MEMORY);
  CHECK_EQ(claimed, 0u);
  CHECK_EQ(fixture.host.used(), 5 * gib);
  CHECK_EQ(fixture.host.refusals(), 1u); }

TEST(cl_device_memory_host_ram, a_card_claim_still_fails_with_the_allocation_failure_while_host_ram_has_room)
{ HostRig fixture;
  std::uint64_t claimed = 0u;
  CHECK_EQ(fixture.rig.memory.claim(CL_MEM_READ_WRITE, 15 * gib, claimed), CL_MEM_OBJECT_ALLOCATION_FAILURE);
  CHECK_EQ(fixture.host.used(), 0u); }

TEST(cl_device_memory_host_ram, an_unclaim_and_a_clear_return_host_claims_to_the_host_ledger)
{ HostRig fixture;
  std::uint64_t first = 0u;
  std::uint64_t second = 0u;
  CHECK_EQ(fixture.rig.memory.claim(CL_MEM_ALLOC_HOST_PTR, 2 * gib, first), CL_SUCCESS);
  fixture.rig.memory.unclaim(first);
  CHECK_EQ(fixture.host.used(), 0u);
  CHECK_EQ(fixture.rig.memory.claim(CL_MEM_ALLOC_HOST_PTR, 3 * gib, second), CL_SUCCESS);
  CHECK(fixture.rig.memory.keep(handle(0x50), second));
  fixture.rig.memory.clear();
  CHECK_EQ(fixture.host.used(), 0u);
  CHECK_EQ(fixture.rig.memory.objects(), 0u); }

TEST(cl_device_memory_host_ram, without_a_host_ledger_host_resident_memory_stays_uncounted)
{ Rig rig;
  std::uint64_t claimed = 7u;
  CHECK_EQ(rig.memory.claim(CL_MEM_ALLOC_HOST_PTR, 40 * gib, claimed), CL_SUCCESS);
  CHECK_EQ(claimed, 0u); }

TEST(cl_device_memory, a_size_no_claim_can_hold_is_refused_by_a_bound_account_and_charges_nothing)
{ Rig rig;
  std::uint64_t claimed = 7u;
  CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, ClDeviceMemory::host_bit, claimed), CL_MEM_OBJECT_ALLOCATION_FAILURE);
  CHECK_EQ(claimed, 0u);
  CHECK_EQ(rig.memory.claim(CL_MEM_READ_WRITE, ~std::uint64_t{0}, claimed), CL_MEM_OBJECT_ALLOCATION_FAILURE);
  CHECK_EQ(claimed, 0u);
  CHECK_EQ(rig.ledger.used(), 0u);
  CHECK(rig.memory.invariants_hold()); }

TEST(cl_device_memory_host_ram, a_host_size_no_claim_can_hold_is_out_of_host_memory_and_charges_nothing)
{ HostRig fixture;
  std::uint64_t claimed = 7u;
  CHECK_EQ(fixture.rig.memory.claim(CL_MEM_ALLOC_HOST_PTR, ~std::uint64_t{0}, claimed), CL_OUT_OF_HOST_MEMORY);
  CHECK_EQ(claimed, 0u);
  CHECK_EQ(fixture.host.used(), 0u);
  CHECK(fixture.rig.memory.invariants_hold()); }

TEST(cl_device_memory, a_staging_buffer_is_claimed_until_the_driver_frees_it_after_its_copy)
{ Rig rig;
  staging = Staging{};
  static const unsigned char source[16] = {};
  cl_context const context = reinterpret_cast<cl_context>(std::uintptr_t{0x70});
  cl_int status = CL_INVALID_VALUE;
  cl_mem const staged = rig.memory.staged_copy(context, 4 * gib, source, status);
  CHECK(staged != nullptr);
  CHECK_EQ(status, CL_SUCCESS);
  CHECK(staging.context == context);
  CHECK_EQ(staging.flags, static_cast<cl_mem_flags>(CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR));
  CHECK_EQ(staging.size, 4 * gib);
  CHECK(staging.host == source);
  CHECK_EQ(rig.ledger.used(), 4 * gib);
  CHECK_EQ(rig.memory.objects(), 1u);
  CHECK(rig.memory.invariants_hold());
  freed_by_the_driver(staged);
  CHECK_EQ(rig.ledger.used(), 0u);
  CHECK_EQ(rig.memory.objects(), 0u);
  CHECK(rig.memory.invariants_hold()); }

TEST(cl_device_memory, staging_past_the_cap_is_refused_before_the_driver_makes_anything)
{ Rig rig;
  staging = Staging{};
  static const unsigned char source[16] = {};
  cl_int status = CL_SUCCESS;
  CHECK(rig.memory.staged_copy(nullptr, 4 * gib, source, status) != nullptr);
  CHECK(rig.memory.staged_copy(nullptr, 4 * gib, source, status) != nullptr);
  CHECK(rig.memory.staged_copy(nullptr, 4 * gib, source, status) != nullptr);
  CHECK(rig.memory.staged_copy(nullptr, 4 * gib, source, status) == nullptr);
  CHECK_EQ(status, CL_MEM_OBJECT_ALLOCATION_FAILURE);
  CHECK_EQ(staging.made, 3u);
  CHECK_EQ(rig.ledger.used(), 12 * gib);
  CHECK(rig.memory.invariants_hold()); }

TEST(cl_device_memory, staging_the_driver_cannot_make_or_hold_gives_its_claim_back)
{ Rig rig;
  staging = Staging{};
  static const unsigned char source[16] = {};
  cl_int status = CL_SUCCESS;
  staging.answer = CL_OUT_OF_RESOURCES;
  CHECK(rig.memory.staged_copy(nullptr, gib, source, status) == nullptr);
  CHECK_EQ(status, CL_OUT_OF_RESOURCES);
  CHECK_EQ(rig.ledger.used(), 0u);
  staging.answer = CL_SUCCESS;
  staging.made_nothing = true;
  CHECK(rig.memory.staged_copy(nullptr, gib, source, status) == nullptr);
  CHECK_EQ(status, CL_OUT_OF_HOST_MEMORY);
  CHECK_EQ(rig.ledger.used(), 0u);
  staging.made_nothing = false;
  destructors.answer = CL_INVALID_MEM_OBJECT;
  CHECK(rig.memory.staged_copy(nullptr, gib, source, status) == nullptr);
  CHECK_EQ(status, CL_OUT_OF_HOST_MEMORY);
  CHECK_EQ(staging.made, 1u);
  CHECK_EQ(staging.released, 1u);
  CHECK_EQ(rig.ledger.used(), 0u);
  CHECK_EQ(rig.memory.objects(), 0u);
  CHECK(rig.memory.invariants_hold()); }

namespace {

const cl_image_format staged_format = {CL_RGBA, CL_UNORM_INT8};

cl_image_desc layers_of_1d(std::size_t width, std::size_t layers)
{
    cl_image_desc desc = {};
    desc.image_type = CL_MEM_OBJECT_IMAGE1D_ARRAY;
    desc.image_width = width;
    desc.image_array_size = layers;
    return desc;
}

}

TEST(cl_device_memory, a_staging_image_is_made_like_its_shape_from_the_bytes_and_claimed_until_the_driver_frees_it)
{ Rig rig;
  staging = Staging{};
  static const unsigned char source[16 * 3 * 4] = {};
  cl_context const    context = reinterpret_cast<cl_context>(std::uintptr_t{0x70});
  const cl_image_desc desc = layers_of_1d(16u, 3u);
  cl_int              status = CL_INVALID_VALUE;
  cl_mem const        staged = rig.memory.staged_image(context, staged_format, desc, source, status);
  CHECK(staged != nullptr);
  CHECK_EQ(status, CL_SUCCESS);
  CHECK(staging.context == context);
  CHECK_EQ(staging.flags, static_cast<cl_mem_flags>(CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR));
  CHECK_EQ(staging.format.image_channel_order, static_cast<cl_channel_order>(CL_RGBA));
  CHECK_EQ(staging.format.image_channel_data_type, static_cast<cl_channel_type>(CL_UNORM_INT8));
  CHECK_EQ(staging.desc.image_type, static_cast<cl_mem_object_type>(CL_MEM_OBJECT_IMAGE1D_ARRAY));
  CHECK_EQ(staging.desc.image_width, 16u);
  CHECK_EQ(staging.desc.image_array_size, 3u);
  CHECK(staging.host == source);
  CHECK_EQ(rig.ledger.used(), 16u * 3u * 4u);
  CHECK_EQ(rig.memory.objects(), 1u);
  CHECK(rig.memory.invariants_hold());
  freed_by_the_driver(staged);
  CHECK_EQ(rig.ledger.used(), 0u);
  CHECK_EQ(rig.memory.objects(), 0u);
  CHECK(rig.memory.invariants_hold()); }

TEST(cl_device_memory, a_staging_image_past_the_cap_or_one_the_driver_cannot_make_or_hold_gives_its_claim_back)
{ Rig rig;
  staging = Staging{};
  static const unsigned char source[16] = {};
  const cl_image_desc huge = layers_of_1d(16384u, 1u << 18);
  cl_int              status = CL_SUCCESS;
  CHECK(rig.memory.staged_image(nullptr, staged_format, huge, source, status) == nullptr);
  CHECK_EQ(status, CL_MEM_OBJECT_ALLOCATION_FAILURE);
  CHECK_EQ(staging.made, 0u);
  CHECK(staging.host == nullptr);
  const cl_image_desc desc = layers_of_1d(4u, 1u);
  staging.answer = CL_IMAGE_FORMAT_NOT_SUPPORTED;
  CHECK(rig.memory.staged_image(nullptr, staged_format, desc, source, status) == nullptr);
  CHECK_EQ(status, CL_IMAGE_FORMAT_NOT_SUPPORTED);
  CHECK_EQ(rig.ledger.used(), 0u);
  staging.answer = CL_SUCCESS;
  staging.made_nothing = true;
  CHECK(rig.memory.staged_image(nullptr, staged_format, desc, source, status) == nullptr);
  CHECK_EQ(status, CL_OUT_OF_HOST_MEMORY);
  CHECK_EQ(rig.ledger.used(), 0u);
  staging.made_nothing = false;
  destructors.answer = CL_INVALID_MEM_OBJECT;
  CHECK(rig.memory.staged_image(nullptr, staged_format, desc, source, status) == nullptr);
  CHECK_EQ(status, CL_OUT_OF_HOST_MEMORY);
  CHECK_EQ(staging.made, 1u);
  CHECK_EQ(staging.released, 1u);
  CHECK_EQ(rig.ledger.used(), 0u);
  CHECK_EQ(rig.memory.objects(), 0u);
  CHECK(rig.memory.invariants_hold()); }

TEST(cl_device_memory, with_no_ledger_bound_staging_is_made_and_charges_nothing)
{ av::FailingBlocks blocks;
  ClDeviceMemory memory(blocks);
  staging = Staging{};
  static const unsigned char source[16] = {};
  cl_int status = CL_INVALID_VALUE;
  CHECK(memory.staged_copy(nullptr, 1000 * gib, source, status) != nullptr);
  CHECK_EQ(status, CL_SUCCESS);
  CHECK_EQ(memory.objects(), 0u);
  CHECK(memory.invariants_hold()); }

TEST(cl_device_memory, an_owner_that_ends_while_the_driver_holds_its_records_keeps_them_and_their_late_callbacks_reach_nothing_of_it)
{ OutlivingBlocks   blocks;
  VramLedger        ledger;
  av::ClFreedMemory freed;
  ledger.learn(16 * gib);
  destructors = Destructors{};
  {
      ClDeviceMemory memory(blocks);
      memory.bind(&ledger, nullptr);
      memory.share(&freed);
      std::uint64_t claimed = 0u;
      CHECK_EQ(memory.claim(CL_MEM_READ_WRITE, 2 * gib, claimed), CL_SUCCESS);
      CHECK(memory.keep(handle(0x10), claimed));
      CHECK_EQ(memory.clear(), 2 * gib);
      CHECK_EQ(memory.claim(CL_MEM_READ_WRITE, 3 * gib, claimed), CL_SUCCESS);
      CHECK(memory.keep(handle(0x20), claimed));
      CHECK_EQ(ledger.used(), 3 * gib);
  }
  CHECK(blocks.live() != 0u);
  freed_by_the_driver(handle(0x10));
  freed_by_the_driver(handle(0x20));
  CHECK_EQ(ledger.used(), 3 * gib);
  CHECK_EQ(freed.total(), 0u); }

TEST(cl_device_memory, an_owner_that_ends_with_every_record_back_from_the_driver_frees_them_all)
{ OutlivingBlocks blocks;
  VramLedger      ledger;
  ledger.learn(16 * gib);
  destructors = Destructors{};
  {
      ClDeviceMemory memory(blocks);
      memory.bind(&ledger, nullptr);
      std::uint64_t claimed = 0u;
      CHECK_EQ(memory.claim(CL_MEM_READ_WRITE, gib, claimed), CL_SUCCESS);
      CHECK(memory.keep(handle(0x10), claimed));
      CHECK(blocks.live() != 0u);
      freed_by_the_driver(handle(0x10));
  }
  CHECK_EQ(blocks.live(), 0u);
  CHECK_EQ(ledger.used(), 0u); }

TEST(cl_device_memory, an_owner_that_ends_while_a_callback_gives_a_claim_back_through_it_waits_for_the_callback_to_leave)
{ OutlivingBlocks                   blocks;
  av::StallingLedger                ledger;
  av::ClFreedMemory                 freed;
  av::ObjectStorage<ClDeviceMemory> owner;
  destructors = Destructors{};
  CHECK(owner.construct(blocks) == av::Status::ok);
  owner.object().bind(&ledger, nullptr);
  owner.object().share(&freed);
  std::uint64_t claimed = 0u;
  CHECK_EQ(owner.object().claim(CL_MEM_READ_WRITE, 3 * gib, claimed), CL_SUCCESS);
  CHECK(owner.object().keep(handle(0x10), claimed));
  ledger.arm();
  pthread_t driver = {};
  CHECK_EQ(pthread_create(&driver, nullptr, &freed_on_a_driver_thread, handle(0x10)), 0);
  CHECK(ledger.wait_inside());
  ledger.ending();
  owner.destroy();
  ledger.ended();
  CHECK_EQ(pthread_join(driver, nullptr), 0);
  CHECK(!ledger.saw_end());
  CHECK_EQ(ledger.used(), 0u);
  CHECK_EQ(freed.total(), 8 * gib);
  CHECK_EQ(blocks.live(), 0u); }

TEST(cl_device_memory, abandoning_a_session_while_a_callback_gives_a_claim_back_waits_for_the_callback_to_leave)
{ OutlivingBlocks    blocks;
  av::StallingLedger ledger;
  destructors = Destructors{};
  ClDeviceMemory memory(blocks);
  memory.bind(&ledger, nullptr);
  std::uint64_t claimed = 0u;
  CHECK_EQ(memory.claim(CL_MEM_READ_WRITE, 3 * gib, claimed), CL_SUCCESS);
  CHECK(memory.keep(handle(0x10), claimed));
  CHECK_EQ(memory.claim(CL_MEM_READ_WRITE, gib, claimed), CL_SUCCESS);
  CHECK(memory.keep(handle(0x20), claimed));
  ledger.arm();
  pthread_t driver = {};
  CHECK_EQ(pthread_create(&driver, nullptr, &freed_on_a_driver_thread, handle(0x10)), 0);
  CHECK(ledger.wait_inside());
  ledger.ending();
  memory.abandon();
  ledger.ended();
  CHECK_EQ(pthread_join(driver, nullptr), 0);
  CHECK(!ledger.saw_end());
  CHECK_EQ(ledger.used(), gib);
  CHECK_EQ(memory.objects(), 0u);
  CHECK(memory.invariants_hold());
  freed_by_the_driver(handle(0x20));
  CHECK_EQ(ledger.used(), gib); }
