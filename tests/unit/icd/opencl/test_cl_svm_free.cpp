#include "harness/framework/test_registry.hpp"
#include "harness/guest/mock_kmt.hpp"
#include "harness/icd/cl_icd_rig.hpp"
#include "harness/icd/cl_running_rig.hpp"
#include "icd/opencl/cl_icd_root.hpp"
#include "icd/opencl/cl_svm_free.hpp"
#include "proto/generated/opencl/cl_protocol_ids.h"
#include "proto/wire/wire_writer.hpp"

#include <cstdint>
#include <cstring>

using av::ClIcdRig;
using av::ClRunningRig;
using av::clicd::ClObject;
using av::clicd::ClSvmFree;

namespace av::clicd {
struct ClIcdRootProbe {
    static ClientTransport *wire(ClIcdRoot &root, cl_context handle)
    { ClObject *const held = root.judged(handle, ClObject::Kind::context);
      return held != nullptr ? root.wire_of(*held) : nullptr; }
};

struct ClSvmFreeProbe {
    static void open_without_an_event(ClSvmFree &command, ClientTransport &wire) { command.wire_ = &wire; }
    static void forget_its_pointers(ClSvmFree &command) { command.pointers_.truncate(0u); }
};
}

using av::clicd::ClIcdRootProbe;
using av::clicd::ClSvmFreeProbe;

namespace {

constexpr std::uint64_t host_gate = 0x7A00u;
constexpr std::uint64_t host_shared = 0x7B000u;

struct Heard {
    std::uint32_t    times;
    cl_command_queue queue;
    cl_uint          count;
    void            *pointers[3];
    void            *user_data;
};

void CL_CALLBACK hear(cl_command_queue queue, cl_uint count, void *pointers[], void *user_data)
{
    Heard *const heard = static_cast<Heard *>(user_data);
    ++heard->times;
    heard->queue = queue;
    heard->count = count;
    for (cl_uint index = 0u; index < count && index < 3u; ++index) heard->pointers[index] = pointers[index];
    heard->user_data = user_data;
}

bool carries(const av::MockKmt &kmt, std::uint32_t index, std::uint64_t value)
{
    const std::uint8_t *const frame = kmt.command_bytes(index);
    if (frame == nullptr) return false;
    const std::uint32_t size = kmt.command_size(index) < av::MockKmt::journal_bytes ? kmt.command_size(index)
                                                                                     : av::MockKmt::journal_bytes;
    for (std::uint32_t at = 0u; at + sizeof value <= size; at++)
        if (std::memcmp(frame + at, &value, sizeof value) == 0) return true;
    return false;
}

bool sets(const av::MockKmt &kmt, std::uint32_t index, std::uint64_t event, cl_int status)
{
    std::uint8_t   wanted[32] = {};
    av::WireWriter writer(wanted, sizeof wanted);
    writer.write_pod(event);
    writer.write_varint(static_cast<std::uint64_t>(status));
    const std::uint8_t *const frame = kmt.command_bytes(index);
    if (frame == nullptr || kmt.command_id(index) != av::clproto::kCmd_clSetUserEventStatus) return false;
    const std::uint32_t size = kmt.command_size(index) < av::MockKmt::journal_bytes ? kmt.command_size(index)
                                                                                     : av::MockKmt::journal_bytes;
    for (std::uint32_t at = 0u; at + writer.offset() <= size; at++)
        if (std::memcmp(frame + at, wanted, writer.offset()) == 0) return true;
    return false;
}

class Home {
public:
    explicit Home(ClIcdRig &rig) : rig_(rig), pool_(rig.platform()) {}

    ClSvmFree *made()
    {
        ClSvmFree *command = nullptr;
        return pool_.create(command, rig_.platform(), pool_, rig_.lock(), rig_.root()) == av::Status::ok ? command
                                                                                                         : nullptr;
    }
    std::uint32_t live() const { return pool_.live(); }

private:
    ClIcdRig                    &rig_;
    av::ObjectPool<ClSvmFree>    pool_;
};

}

TEST(cl_svm_free, a_command_that_ran_hands_its_own_copy_of_the_pointers_to_the_callback_then_ends_its_gate)
{ ClIcdRig     rig;
  ClRunningRig run(rig);
  CHECK(run.made());
  if (!run.made()) return;
  av::ClientTransport *const wire = ClIcdRootProbe::wire(rig.root(), run.context());
  Home                       home(rig);
  ClSvmFree *const           command = home.made();
  CHECK(wire != nullptr && command != nullptr);
  if (wire == nullptr || command == nullptr) return;
  int   first = 0, second = 0;
  void *pointers[2] = {&first, &second};
  Heard heard = {};
  CHECK_STATUS(command->take(run.queue(), run.context(), pointers, 2u, &hear, &heard), av::Status::ok);
  pointers[0] = nullptr;
  pointers[1] = nullptr;
  command->gate(*wire, host_gate);
  CHECK(command->invariants_hold());
  rig.host().cl_result(CL_SUCCESS);
  rig.host().cl_result(CL_SUCCESS);
  const std::uint32_t sent = rig.kmt().commands();
  command->complete(CL_COMPLETE);
  CHECK_EQ(heard.times, 1u);
  CHECK(heard.queue == run.queue());
  CHECK_EQ(heard.count, 2u);
  CHECK(heard.pointers[0] == &first);
  CHECK(heard.pointers[1] == &second);
  CHECK(heard.user_data == &heard);
  CHECK_EQ(rig.kmt().commands(), sent + 2u);
  CHECK(sets(rig.kmt(), sent, host_gate, CL_COMPLETE));
  CHECK_EQ(rig.kmt().command_id(sent + 1u), av::clproto::kCmd_clReleaseEvent);
  CHECK(carries(rig.kmt(), sent + 1u, host_gate));
  CHECK_EQ(home.live(), 0u);
  CHECK_EQ(rig.kmt().queued_answers(), 0u); }

TEST(cl_svm_free, a_command_with_no_callback_frees_each_pointer_through_the_icd_once_it_has_run)
{ ClIcdRig     rig;
  ClRunningRig run(rig);
  CHECK(run.made());
  if (!run.made()) return;
  rig.host().cl_handle(host_shared, CL_SUCCESS);
  void *const first = rig.root().svm_alloc(run.context(), CL_MEM_READ_WRITE, 256u, 0u);
  rig.host().cl_handle(host_shared + 0x1000u, CL_SUCCESS);
  void *const second = rig.root().svm_alloc(run.context(), CL_MEM_READ_WRITE, 256u, 0u);
  av::ClientTransport *const wire = ClIcdRootProbe::wire(rig.root(), run.context());
  Home                       home(rig);
  ClSvmFree *const           command = home.made();
  CHECK(first != nullptr && second != nullptr && wire != nullptr && command != nullptr);
  if (first == nullptr || second == nullptr || wire == nullptr || command == nullptr) return;
  void *pointers[2] = {first, second};
  CHECK_STATUS(command->take(run.queue(), run.context(), pointers, 2u, nullptr, nullptr), av::Status::ok);
  command->gate(*wire, host_gate);
  for (int answer = 0; answer < 4; ++answer) rig.host().cl_result(CL_SUCCESS);
  const std::uint32_t sent = rig.kmt().commands();
  command->complete(CL_COMPLETE);
  CHECK_EQ(rig.kmt().commands(), sent + 4u);
  CHECK_EQ(rig.kmt().command_id(sent), av::clproto::kCmd_clSVMFree);
  CHECK(carries(rig.kmt(), sent, host_shared));
  CHECK_EQ(rig.kmt().command_id(sent + 1u), av::clproto::kCmd_clSVMFree);
  CHECK(carries(rig.kmt(), sent + 1u, host_shared + 0x1000u));
  CHECK(sets(rig.kmt(), sent + 2u, host_gate, CL_COMPLETE));
  CHECK_EQ(rig.kmt().command_id(sent + 3u), av::clproto::kCmd_clReleaseEvent);
  rig.root().svm_free(run.context(), first);
  CHECK_EQ(rig.kmt().commands(), sent + 4u);
  CHECK_EQ(home.live(), 0u);
  CHECK_EQ(rig.kmt().queued_answers(), 0u); }

TEST(cl_svm_free, a_command_whose_marker_failed_hands_nothing_back_and_ends_its_gate_with_the_same_failure)
{ ClIcdRig     rig;
  ClRunningRig run(rig);
  CHECK(run.made());
  if (!run.made()) return;
  av::ClientTransport *const wire = ClIcdRootProbe::wire(rig.root(), run.context());
  Home                       home(rig);
  ClSvmFree *const           command = home.made();
  CHECK(wire != nullptr && command != nullptr);
  if (wire == nullptr || command == nullptr) return;
  int   only = 0;
  void *pointers[1] = {&only};
  Heard heard = {};
  CHECK_STATUS(command->take(run.queue(), run.context(), pointers, 1u, &hear, &heard), av::Status::ok);
  command->gate(*wire, host_gate);
  rig.host().cl_result(CL_SUCCESS);
  rig.host().cl_result(CL_SUCCESS);
  const std::uint32_t sent = rig.kmt().commands();
  command->complete(CL_EXEC_STATUS_ERROR_FOR_EVENTS_IN_WAIT_LIST);
  CHECK_EQ(heard.times, 0u);
  CHECK_EQ(rig.kmt().commands(), sent + 2u);
  CHECK(sets(rig.kmt(), sent, host_gate, CL_EXEC_STATUS_ERROR_FOR_EVENTS_IN_WAIT_LIST));
  CHECK(!sets(rig.kmt(), sent, host_gate, CL_COMPLETE));
  CHECK_EQ(rig.kmt().command_id(sent + 1u), av::clproto::kCmd_clReleaseEvent);
  CHECK_EQ(home.live(), 0u);
  CHECK_EQ(rig.kmt().queued_answers(), 0u); }

TEST(cl_svm_free, a_command_that_never_had_a_gate_asks_the_host_nothing_as_it_ends)
{ ClIcdRig     rig;
  ClRunningRig run(rig);
  CHECK(run.made());
  if (!run.made()) return;
  Home             home(rig);
  ClSvmFree *const command = home.made();
  CHECK(command != nullptr);
  if (command == nullptr) return;
  int   only = 0;
  void *pointers[1] = {&only};
  Heard heard = {};
  CHECK_STATUS(command->take(run.queue(), run.context(), pointers, 1u, &hear, &heard), av::Status::ok);
  const std::uint32_t sent = rig.kmt().commands();
  command->complete(CL_COMPLETE);
  CHECK_EQ(heard.times, 1u);
  CHECK_EQ(rig.kmt().commands(), sent);
  CHECK_EQ(home.live(), 0u); }

TEST(cl_svm_free, a_command_takes_one_list_of_at_least_one_pointer_and_takes_none_without_room_for_it)
{ ClIcdRig     rig;
  ClRunningRig run(rig);
  CHECK(run.made());
  if (!run.made()) return;
  Home             home(rig);
  ClSvmFree *const command = home.made();
  CHECK(command != nullptr);
  if (command == nullptr) return;
  int   only = 0;
  void *pointers[1] = {&only};
  CHECK_STATUS(command->take(run.queue(), run.context(), nullptr, 1u, nullptr, nullptr), av::Status::invalid_parameter);
  CHECK_STATUS(command->take(run.queue(), run.context(), pointers, 0u, nullptr, nullptr), av::Status::invalid_parameter);
  rig.platform().fail_allocation_at(1u);
  CHECK_STATUS(command->take(run.queue(), run.context(), pointers, 1u, nullptr, nullptr), av::Status::no_memory);
  rig.platform().fail_allocation_at(0u);
  CHECK(command->invariants_hold());
  CHECK_STATUS(command->take(run.queue(), run.context(), pointers, 1u, nullptr, nullptr), av::Status::ok);
  CHECK_STATUS(command->take(run.queue(), run.context(), pointers, 1u, nullptr, nullptr), av::Status::invalid_parameter);
  CHECK(command->invariants_hold());
  rig.host().cl_result(CL_SUCCESS);
  command->complete(CL_OUT_OF_HOST_MEMORY);
  CHECK_EQ(home.live(), 0u);
  CHECK_EQ(rig.kmt().queued_answers(), 1u); }

TEST(cl_svm_free, the_invariant_catches_a_gate_with_no_event_and_a_callback_with_no_pointers)
{ ClIcdRig     rig;
  ClRunningRig run(rig);
  CHECK(run.made());
  if (!run.made()) return;
  av::ClientTransport *const wire = ClIcdRootProbe::wire(rig.root(), run.context());
  Home                       home(rig);
  ClSvmFree *const           first = home.made();
  ClSvmFree *const           second = home.made();
  CHECK(wire != nullptr && first != nullptr && second != nullptr);
  if (wire == nullptr || first == nullptr || second == nullptr) return;
  CHECK(first->invariants_hold());
  ClSvmFreeProbe::open_without_an_event(*first, *wire);
  CHECK(!first->invariants_hold());
  int   only = 0;
  void *pointers[1] = {&only};
  Heard heard = {};
  CHECK_STATUS(second->take(run.queue(), run.context(), pointers, 1u, &hear, &heard), av::Status::ok);
  CHECK(second->invariants_hold());
  ClSvmFreeProbe::forget_its_pointers(*second);
  CHECK(!second->invariants_hold()); }
