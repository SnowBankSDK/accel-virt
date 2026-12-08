#include "core/log/driver_log.hpp"
#include "executor/executor_log.hpp"
#include "executor/opencl/opencl_backend.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"

#include <CL/cl.h>

#include <cstdint>

using av::OpenClBackend;
using av::clproto::HandleKind;

extern "C" const char *av_test_asan_options(void);
extern "C" const char *av_test_asan_options(void)
{
    return "protect_shadow_gap=0:detect_leaks=0";
}

namespace {

constexpr std::uint32_t fake_objects = 64u;

struct FakeCl {
    int           references[fake_objects] = {};
    std::uint32_t svm_frees = 0u;
    void         *last_svm_free = nullptr;
    cl_context    last_svm_context = nullptr;
    int           context_references_at_free = 0;
    std::uintptr_t next = 0x1000u;
};

FakeCl fake;

std::uint32_t slot_of(const void *object)
{
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(object) / 0x10u) % fake_objects;
}

void *made()
{
    fake.next += 0x10u;
    void *const object = reinterpret_cast<void *>(fake.next);
    fake.references[slot_of(object)] = 1;
    return object;
}

int references(const void *object) { return fake.references[slot_of(object)]; }

struct Lines {
    Lines() : sink(), executor(sink), log(executor.opencl()) {}

    av::RecordingLog sink;
    av::ExecutorLog  executor;
    av::DriverLog   &log;
};

class Rig {
public:
    Rig() : lines_(), backend_(lines_.log), kernel_(nullptr), context_(nullptr)
    { fake = FakeCl{};
      kernel_ = static_cast<cl_kernel>(made());
      context_ = static_cast<cl_context>(made());
      backend_.made(HandleKind::kernel, kernel_); }
    ~Rig() { backend_.shut_down(); }

    OpenClBackend &backend() { return backend_; }
    cl_kernel      kernel() const { return kernel_; }
    cl_context     context() const { return context_; }

    cl_mem buffer()
    { cl_mem const object = static_cast<cl_mem>(made());
      backend_.made(HandleKind::mem, object);
      return object; }

    cl_int name(cl_uint index, cl_mem object)
    { return backend_.set_kernel_argument(kernel_, index, sizeof object, &object, HandleKind::mem, object); }

    void guest_releases(cl_mem object)
    { CHECK_EQ(backend_.on_clReleaseMemObject(object), CL_SUCCESS);
      backend_.released(HandleKind::mem, object); }

private:
    Lines         lines_;
    OpenClBackend backend_;
    cl_kernel     kernel_;
    cl_context    context_;
};

}

extern "C" {

CL_API_ENTRY cl_int CL_API_CALL clSetKernelArg(cl_kernel, cl_uint arg_index, size_t, const void *)
{ return arg_index < 8u ? CL_SUCCESS : CL_INVALID_ARG_INDEX; }

CL_API_ENTRY cl_int CL_API_CALL clSetKernelArgSVMPointer(cl_kernel, cl_uint, const void *) { return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clSetKernelExecInfo(cl_kernel, cl_kernel_exec_info, size_t, const void *)
{ return CL_SUCCESS; }

CL_API_ENTRY cl_kernel CL_API_CALL clCloneKernel(cl_kernel, cl_int *errcode_ret)
{ if (errcode_ret != nullptr) *errcode_ret = CL_SUCCESS;
  return static_cast<cl_kernel>(made()); }

CL_API_ENTRY cl_int CL_API_CALL clReleaseKernel(cl_kernel kernel)
{ fake.references[slot_of(kernel)]--;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clRetainMemObject(cl_mem memobj)
{ fake.references[slot_of(memobj)]++;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clReleaseMemObject(cl_mem memobj)
{ fake.references[slot_of(memobj)]--;
  return CL_SUCCESS; }

CL_API_ENTRY void *CL_API_CALL clSVMAlloc(cl_context, cl_svm_mem_flags, size_t, cl_uint)
{ fake.next += 0x1000u;
  return reinterpret_cast<void *>(fake.next); }

CL_API_ENTRY void CL_API_CALL clSVMFree(cl_context context, void *svm_pointer)
{ fake.svm_frees++;
  fake.last_svm_free = svm_pointer;
  fake.last_svm_context = context;
  fake.context_references_at_free = context != nullptr ? fake.references[slot_of(context)] : 0; }

CL_API_ENTRY cl_int CL_API_CALL clRetainContext(cl_context context)
{ if (context == nullptr) return CL_INVALID_CONTEXT;
  fake.references[slot_of(context)]++;
  return CL_SUCCESS; }

CL_API_ENTRY cl_int CL_API_CALL clReleaseContext(cl_context context)
{ fake.references[slot_of(context)]--;
  return CL_SUCCESS; }

}

TEST(opencl_backend_kernel_args, a_buffer_the_guest_released_lives_while_a_kernel_argument_names_it)
{ Rig rig;
  cl_mem const buffer = rig.buffer();
  CHECK_EQ(rig.name(0u, buffer), CL_SUCCESS);
  CHECK_EQ(references(buffer), 2);
  rig.guest_releases(buffer);
  CHECK_EQ(references(buffer), 1);
  CHECK(rig.backend().handle_for(HandleKind::mem, reinterpret_cast<std::uintptr_t>(buffer)) == nullptr);
  rig.backend().released(HandleKind::kernel, rig.kernel());
  CHECK_EQ(references(buffer), 0); }

TEST(opencl_backend_kernel_args, a_buffer_is_let_go_when_its_argument_names_another_and_a_refused_argument_names_nothing)
{ Rig rig;
  cl_mem const first = rig.buffer();
  cl_mem const second = rig.buffer();
  CHECK_EQ(rig.name(0u, first), CL_SUCCESS);
  rig.guest_releases(first);
  CHECK_EQ(references(first), 1);
  CHECK_EQ(rig.name(0u, second), CL_SUCCESS);
  CHECK_EQ(references(first), 0);
  CHECK_EQ(rig.name(9u, first), CL_INVALID_ARG_INDEX);
  CHECK_EQ(references(second), 2); }

TEST(opencl_backend_kernel_args, a_clone_keeps_what_its_source_names_after_the_source_is_gone)
{ Rig rig;
  cl_mem const buffer = rig.buffer();
  CHECK_EQ(rig.name(1u, buffer), CL_SUCCESS);
  cl_int error = CL_INVALID_VALUE;
  cl_kernel const clone = rig.backend().on_clCloneKernel(rig.kernel(), &error);
  CHECK(clone != nullptr);
  CHECK_EQ(error, CL_SUCCESS);
  CHECK_EQ(references(buffer), 3);
  rig.backend().made(HandleKind::kernel, clone);
  rig.guest_releases(buffer);
  rig.backend().released(HandleKind::kernel, rig.kernel());
  CHECK_EQ(references(buffer), 1);
  rig.backend().released(HandleKind::kernel, clone);
  CHECK_EQ(references(buffer), 0); }

TEST(opencl_backend_kernel_args, an_svm_block_a_kernel_argument_names_is_freed_only_once_no_argument_names_it)
{ Rig rig;
  std::uint8_t *const block = static_cast<std::uint8_t *>(rig.backend().on_clSVMAlloc(rig.context(), 0u, 4096u, 0u));
  CHECK(block != nullptr);
  if (block == nullptr) return;
  CHECK_EQ(rig.backend().on_clSetKernelArgSVMPointer(rig.kernel(), 2u, block + 64), CL_SUCCESS);
  rig.backend().on_clSVMFree(rig.context(), block);
  CHECK_EQ(fake.svm_frees, 0u);
  CHECK(rig.backend().svm_for(reinterpret_cast<std::uintptr_t>(block), 1u) == nullptr);
  CHECK_EQ(rig.backend().on_clSetKernelArgSVMPointer(rig.kernel(), 2u, nullptr), CL_SUCCESS);
  CHECK_EQ(fake.svm_frees, 1u);
  CHECK(fake.last_svm_free == block); }

TEST(opencl_backend_kernel_args, an_svm_block_the_kernel_s_pointer_list_names_is_freed_when_the_list_drops_it)
{ Rig rig;
  void *const first = rig.backend().on_clSVMAlloc(rig.context(), 0u, 4096u, 0u);
  void *const second = rig.backend().on_clSVMAlloc(rig.context(), 0u, 4096u, 0u);
  void *const both[2] = {first, second};
  CHECK_EQ(rig.backend().on_clSetKernelExecInfo(rig.kernel(), CL_KERNEL_EXEC_INFO_SVM_PTRS, sizeof both, both),
           CL_SUCCESS);
  rig.backend().on_clSVMFree(rig.context(), second);
  CHECK_EQ(fake.svm_frees, 0u);
  CHECK_EQ(rig.backend().on_clSetKernelExecInfo(rig.kernel(), CL_KERNEL_EXEC_INFO_SVM_PTRS, sizeof first, &first),
           CL_SUCCESS);
  CHECK_EQ(fake.svm_frees, 1u);
  CHECK(fake.last_svm_free == second);
  rig.backend().on_clSVMFree(rig.context(), first);
  CHECK_EQ(fake.svm_frees, 1u);
  rig.backend().released(HandleKind::kernel, rig.kernel());
  CHECK_EQ(fake.svm_frees, 2u);
  CHECK(fake.last_svm_free == first); }

TEST(opencl_backend_kernel_args, shutting_down_lets_go_of_every_argument_and_frees_every_block_held_back)
{ Rig rig;
  cl_mem const buffer = rig.buffer();
  CHECK_EQ(rig.name(0u, buffer), CL_SUCCESS);
  void *const block = rig.backend().on_clSVMAlloc(rig.context(), 0u, 4096u, 0u);
  CHECK_EQ(rig.backend().on_clSetKernelArgSVMPointer(rig.kernel(), 1u, block), CL_SUCCESS);
  rig.backend().on_clSVMFree(rig.context(), block);
  CHECK_EQ(fake.svm_frees, 0u);
  rig.backend().shut_down();
  CHECK_EQ(references(buffer), 0);
  CHECK_EQ(fake.svm_frees, 1u); }

TEST(opencl_backend_kernel_args, a_block_is_freed_through_the_context_that_allocated_it_whatever_context_the_guest_names)
{ Rig rig;
  cl_context const other = static_cast<cl_context>(made());
  void *const first = rig.backend().on_clSVMAlloc(rig.context(), 0u, 4096u, 0u);
  void *const second = rig.backend().on_clSVMAlloc(rig.context(), 0u, 4096u, 0u);
  CHECK_EQ(references(rig.context()), 3);
  rig.backend().on_clSVMFree(nullptr, first);
  CHECK_EQ(fake.svm_frees, 1u);
  CHECK(fake.last_svm_free == first);
  CHECK(fake.last_svm_context == rig.context());
  rig.backend().on_clSVMFree(other, second);
  CHECK_EQ(fake.svm_frees, 2u);
  CHECK(fake.last_svm_context == rig.context());
  CHECK_EQ(references(rig.context()), 1);
  CHECK_EQ(references(other), 1); }

TEST(opencl_backend_kernel_args, a_block_held_back_is_freed_through_its_context_after_the_guest_released_that_context)
{ Rig rig;
  cl_context const owner = static_cast<cl_context>(made());
  void *const block = rig.backend().on_clSVMAlloc(owner, 0u, 4096u, 0u);
  CHECK(block != nullptr);
  CHECK_EQ(rig.backend().on_clSetKernelArgSVMPointer(rig.kernel(), 0u, block), CL_SUCCESS);
  rig.backend().on_clSVMFree(owner, block);
  CHECK_EQ(fake.svm_frees, 0u);
  static_cast<void>(::clReleaseContext(owner));
  CHECK_EQ(references(owner), 1);
  rig.backend().released(HandleKind::kernel, rig.kernel());
  CHECK_EQ(fake.svm_frees, 1u);
  CHECK(fake.last_svm_free == block);
  CHECK(fake.last_svm_context == owner);
  CHECK_EQ(fake.context_references_at_free, 1);
  CHECK_EQ(references(owner), 0); }

TEST(opencl_backend_kernel_args, an_allocation_whose_context_cannot_be_held_is_freed_at_once_and_answers_nothing)
{ Rig rig;
  CHECK(rig.backend().on_clSVMAlloc(nullptr, 0u, 4096u, 0u) == nullptr);
  CHECK_EQ(fake.svm_frees, 1u); }

TEST(opencl_backend_kernel_args, shutting_down_frees_every_block_the_guest_left_allocated_through_its_own_context)
{ Rig rig;
  cl_context const other = static_cast<cl_context>(made());
  void *const first = rig.backend().on_clSVMAlloc(rig.context(), 0u, 4096u, 0u);
  void *const second = rig.backend().on_clSVMAlloc(other, 0u, 4096u, 0u);
  CHECK(first != nullptr);
  CHECK(second != nullptr);
  static_cast<void>(::clReleaseContext(other));
  rig.backend().shut_down();
  CHECK_EQ(fake.svm_frees, 2u);
  CHECK_EQ(references(rig.context()), 1);
  CHECK_EQ(references(other), 0);
  CHECK(rig.backend().svm_for(reinterpret_cast<std::uintptr_t>(first), 1u) == nullptr); }
