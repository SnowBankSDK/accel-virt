#include "executor/opencl/opencl_backend.hpp"

#include "executor/opencl/cl_buffer_bounds.hpp"
#include "executor/opencl/cl_sampler_arguments.hpp"

#include "executor/opencl/cl_image_bytes.hpp"
#include "executor/teardown_budget.hpp"
#include "executor/byte_ledger.hpp"

#include "core/support/extension_words.hpp"
#include "core/support/growable_array.hpp"

#include "core/log/driver_log.hpp"
#include "executor/opencl/gl_sharing_proof.hpp"
#include "executor/sharing/shared_image_shape.hpp"
#include "executor/sharing/shared_payload.hpp"

#include "executor/opengl/opengl_backend.hpp"

#include <CL/cl_gl.h>

#include "executor/shim/gl_context.hpp"
#include "executor/host_lifecycle_gate.hpp"
#include "executor/shim/gl_display.hpp"
#include "executor/shim/gl_host_import.hpp"
#include "executor/shim/gl_shared_buffer.hpp"
#include "executor/shim/opencl_device.hpp"

#include "core/support/untestable.hpp"
#include "core/trace/function_scope.hpp"
#include "proto/submission/blob_role.hpp"
#include "device/abi/av_executor.h"
#include "executor/host_memory_source.hpp"
#include "executor/import_table.hpp"
#include "executor/source_memory.hpp"
#include "proto/d3d/dxgi_format.hpp"
#include "proto/resources/cl_blob_backing.hpp"
#include "executor/shim/opencl_device.hpp"
#include "proto/generated/opencl/cl_command_names.h"
#include "proto/generated/opencl/cl_dispatch_server.h"
#include "proto/generated/opencl/cl_protocol_ids.h"
#include "proto/wire/wire_reader.hpp"
#include "proto/wire/wire_writer.hpp"

#include <CL/cl_ext.h>
#include <string.h>

namespace av {

namespace {
constexpr cl_device_type defined_types = CL_DEVICE_TYPE_DEFAULT | CL_DEVICE_TYPE_CPU | CL_DEVICE_TYPE_GPU |
                                         CL_DEVICE_TYPE_ACCELERATOR | CL_DEVICE_TYPE_CUSTOM;

constexpr const char *gl_sharing = "cl_khr_gl_sharing";
constexpr uint64_t shared_object_nanoseconds = 1000000000u;
constexpr const char *external_memory = "cl_khr_external_memory";

constexpr clproto::HandleKind release_order[] = {
    clproto::HandleKind::event,   clproto::HandleKind::kernel,        clproto::HandleKind::program,
    clproto::HandleKind::sampler, clproto::HandleKind::mem,           clproto::HandleKind::command_queue,
    clproto::HandleKind::context, clproto::HandleKind::device};

uint64_t number_of(const void *object)
{
    AV_SCOPE("number_of");
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(object));
}

}

OpenClBackend::OpenClBackend(DriverLog &lines) : OpenClBackend(heap_, lines)
{
    AV_SCOPE("OpenClBackend::OpenClBackend");
}

OpenClBackend::OpenClBackend(BlockSource &blocks, DriverLog &lines)
    : clproto::RealDispatch(guest_), heap_(), blocks_(blocks), bound_(nullptr), lifecycle_(nullptr), envelope_(), arguments_(), binaries_(), il_(), argument_kinds_(),
      vehicle_(), import_(), buffers_(), renderbuffer_textures_(), object_bytes_(),
      direct_(blocks, vehicle_, renderbuffer_textures_), copied_(blocks, object_bytes_, renderbuffer_textures_, device_memory_, guest_wait_),
      gl_(nullptr), reaches_gl_(false), imports_(false), context_(nullptr), queue_(nullptr), handles_(blocks),
      shares_(blocks, Pool::paged),
       svm_(blocks), mapped_(blocks), uses_(blocks, events_), kernel_arguments_(blocks), svm_blocks_(blocks, kernel_arguments_, uses_), device_memory_(blocks), sources_(blocks), guest_(), arena_(guest_, lines), imported_(nullptr), events_(blocks), user_events_(blocks), drain_markers_(blocks), read_ahead_(shares_, handles_), clock_(), queue_wait_(clock_), guest_wait_(queue_wait_, user_events_), fresh_(queue_wait_, uses_), pacer_(), transfers_(guest_wait_), paced_queue_(nullptr), marker_(nullptr), ran_(0u),
      lost_(false), lines_(lines)
{
    AV_SCOPE("OpenClBackend::OpenClBackend");
}

void OpenClBackend::use_vram(ByteLedger *vram, ByteLedger *host)
{
    AV_SCOPE("OpenClBackend::use_vram");
    device_memory_.bind(vram, host);
}

void OpenClBackend::use_freed(ClFreedMemory *freed)
{
    AV_SCOPE("OpenClBackend::use_freed");
    fresh_.share(freed);
    device_memory_.share(freed);
}

bool OpenClBackend::initialize(const OpenClDevice *device, const GlDisplay *display, const OpenGlBackend *share,
                               const ImportTable &imports)
{
    AV_SCOPE("OpenClBackend::initialize");
    imported_ = &imports;
    bound_ = device;
    lifecycle_ = display != nullptr ? display->lifecycle() : nullptr;
    if (bound_ == nullptr) return false;
    static_cast<void>(envelope_.identify(static_cast<cl_platform_id>(bound_->platform()),
                                         static_cast<cl_device_id>(bound_->device())));
    const GlContextAttributes plain(nullptr);
    if (display == nullptr || !display->open() ||
        !vehicle_.open(*display, plain, share != nullptr ? &share->context() : nullptr))
        return share == nullptr;
    import_.configure(vehicle_);
    buffers_.configure(vehicle_, import_);
    renderbuffer_textures_.configure(vehicle_, *display);
    object_bytes_.configure(vehicle_);
    direct_.configure(*display);
    if (shares_with_gl(*display)) {
        gl_ = &direct_;
        imports_ = buffers_.makes_buffers();
        reaches_gl_ = true;
    } else {
        reaches_gl_ = copy_gl_objects();
    }
    if (!reaches_gl_ || (share == nullptr && !imports_)) close_vehicle();
    return reaches_gl_ || share == nullptr;
}

bool OpenClBackend::copy_gl_objects()
{
    AV_SCOPE("OpenClBackend::copy_gl_objects");
    if (!object_bytes_.moves_bytes()) return false;
    object_bytes_.report(lines_);
    gl_ = &copied_;
    imports_ = false;
    return true;
}

void OpenClBackend::close_vehicle()
{
    AV_SCOPE("OpenClBackend::close_vehicle");
    if (gl_ != nullptr) gl_->forget_all();
    gl_ = nullptr;
    imports_ = false;
    object_bytes_.give_back();
    renderbuffer_textures_.give_back();
    buffers_.give_back();
    import_.give_back();
    vehicle_.close();
}

cl_int OpenClBackend::capped_device_info(cl_device_id device, cl_device_info param_name, size_t param_value_size,
                                         void *param_value, size_t *param_value_size_ret)
{
    AV_SCOPE("OpenClBackend::capped_device_info");
    if (param_name == CL_DEVICE_GLOBAL_FREE_MEMORY_AMD) {
        if (!device_memory_.bound())
            return RealDispatch::on_clGetDeviceInfo(device, param_name, param_value_size, param_value,
                                                    param_value_size_ret);
        constexpr size_t entries = 2u;
        if (param_value_size_ret != nullptr) *param_value_size_ret = entries * sizeof(size_t);
        if (param_value == nullptr) return CL_SUCCESS;
        if (param_value_size < sizeof(size_t)) return CL_INVALID_VALUE;
        size_t *const kilobytes = static_cast<size_t *>(param_value);
        const size_t  free_kib = static_cast<size_t>(device_memory_.free_bytes() / 1024u);
        kilobytes[0] = free_kib;
        if (param_value_size >= entries * sizeof(size_t)) kilobytes[1] = free_kib;
        return CL_SUCCESS;
    }
    cl_ulong     host_value = 0u;
    const cl_int asked = RealDispatch::on_clGetDeviceInfo(device, param_name, sizeof host_value, &host_value, nullptr);
    if (asked != CL_SUCCESS) return asked;
    if (param_value_size_ret != nullptr) *param_value_size_ret = sizeof host_value;
    if (param_value == nullptr) return CL_SUCCESS;
    if (param_value_size < sizeof host_value) return CL_INVALID_VALUE;
    const cl_ulong advertised = device_memory_.advertised();
    *static_cast<cl_ulong *>(param_value) = host_value < advertised ? host_value : advertised;
    return CL_SUCCESS;
}

cl_int OpenClBackend::on_clGetDeviceInfo(cl_device_id device, cl_device_info param_name,
                                         size_t param_value_size, void *param_value,
                                         size_t *param_value_size_ret)
{
    AV_SCOPE("OpenClBackend::on_clGetDeviceInfo");
    if (param_name == CL_DEVICE_GLOBAL_MEM_SIZE || param_name == CL_DEVICE_MAX_MEM_ALLOC_SIZE ||
        param_name == CL_DEVICE_GLOBAL_FREE_MEMORY_AMD)
        return capped_device_info(device, param_name, param_value_size, param_value, param_value_size_ret);
    if (param_name != CL_DEVICE_EXTENSIONS)
        return RealDispatch::on_clGetDeviceInfo(device, param_name, param_value_size, param_value,
                                                param_value_size_ret);
    size_t       host_bytes = 0u;
    const cl_int sized = RealDispatch::on_clGetDeviceInfo(device, CL_DEVICE_EXTENSIONS, 0u, nullptr, &host_bytes);
    if (sized != CL_SUCCESS) return sized;
    GrowableArray<char> host(blocks_, Pool::paged);
    if (host_bytes > GrowableArray<char>::most_values ||
        host.resize(static_cast<uint32_t>(host_bytes), '\0') != Status::ok)
        return CL_OUT_OF_HOST_MEMORY;
    const cl_int asked =
        RealDispatch::on_clGetDeviceInfo(device, CL_DEVICE_EXTENSIONS, host_bytes, host.begin(), nullptr);
    if (asked != CL_SUCCESS) return asked;
    ExtensionWords shown(blocks_, Pool::paged);
    if (shown.hold(host.begin(), host_bytes) != Status::ok) return CL_OUT_OF_HOST_MEMORY;
    if (!reaches_gl_) shown.strike(gl_sharing);
    if (!imports_) shown.strike(external_memory);
    else if (shown.add(external_memory) != Status::ok) return CL_OUT_OF_HOST_MEMORY;
    const size_t needed = shown.length() + 1u;
    if (param_value_size_ret != nullptr) *param_value_size_ret = needed;
    if (param_value == nullptr) return CL_SUCCESS;
    if (param_value_size < needed) return CL_INVALID_VALUE;
    __builtin_memcpy(param_value, shown.text(), needed);
    return CL_SUCCESS;
}

cl_int OpenClBackend::on_clGetProgramInfo(cl_program program, cl_program_info param_name, size_t param_value_size,
                                          void *param_value, size_t *param_value_size_ret)
{
    AV_SCOPE("OpenClBackend::on_clGetProgramInfo");
    if (param_name == CL_PROGRAM_BINARIES)
        return sealed_binaries(program, param_value_size, param_value, param_value_size_ret);
    if (param_name != CL_PROGRAM_BINARY_SIZES)
        return RealDispatch::on_clGetProgramInfo(program, param_name, param_value_size, param_value,
                                                 param_value_size_ret);
    size_t        sizes[max_program_devices] = {};
    const cl_uint devices = program_binary_sizes(program, sizes);
    if (devices == 0u) return CL_INVALID_PROGRAM;
    for (cl_uint index = 0u; index < devices; ++index) sizes[index] = envelope_.sealed_bytes(sizes[index]);
    const size_t answer = devices * sizeof(size_t);
    if (param_value_size_ret != nullptr) *param_value_size_ret = answer;
    if (param_value == nullptr) return CL_SUCCESS;
    if (param_value_size < answer) return CL_INVALID_VALUE;
    __builtin_memcpy(param_value, sizes, answer);
    return CL_SUCCESS;
}

cl_uint OpenClBackend::program_binary_sizes(cl_program program, size_t *sizes)
{
    AV_SCOPE("OpenClBackend::program_binary_sizes");
    cl_uint devices = 0u;
    if (::clGetProgramInfo(program, CL_PROGRAM_NUM_DEVICES, sizeof devices, &devices, nullptr) != CL_SUCCESS ||
        devices == 0u || devices > max_program_devices)
        return 0u;
    if (::clGetProgramInfo(program, CL_PROGRAM_BINARY_SIZES, devices * sizeof(size_t), sizes, nullptr) != CL_SUCCESS)
        return 0u;
    if (!envelope_.identified())
        for (cl_uint index = 0u; index < devices; ++index) sizes[index] = 0u;
    return devices;
}

cl_int OpenClBackend::sealed_binaries(cl_program program, size_t param_value_size, void *param_value,
                                      size_t *param_value_size_ret)
{
    AV_SCOPE("OpenClBackend::sealed_binaries");
    size_t        sizes[max_program_devices] = {};
    const cl_uint devices = program_binary_sizes(program, sizes);
    if (devices == 0u) return CL_INVALID_PROGRAM;
    size_t host_total = 0u;
    size_t sealed_total = 0u;
    for (cl_uint index = 0u; index < devices; ++index) {
        if (__builtin_add_overflow(host_total, sizes[index], &host_total) ||
            __builtin_add_overflow(sealed_total, envelope_.sealed_bytes(sizes[index]), &sealed_total))
            return CL_OUT_OF_RESOURCES;
    }
    if (param_value_size_ret != nullptr) *param_value_size_ret = sealed_total;
    if (param_value == nullptr || sealed_total == 0u) return CL_SUCCESS;
    if (param_value_size < sealed_total) return CL_INVALID_VALUE;
    if (!binaries_.reserve(host_total)) return CL_OUT_OF_HOST_MEMORY;
    unsigned char *host[max_program_devices] = {};
    size_t         at = 0u;
    for (cl_uint index = 0u; index < devices; ++index) {
        host[index] = sizes[index] != 0u ? binaries_.bytes() + at : nullptr;
        at += sizes[index];
    }
    const cl_int fetched = ::clGetProgramInfo(program, CL_PROGRAM_BINARIES, devices * sizeof host[0], host, nullptr);
    if (fetched != CL_SUCCESS) return fetched;
    uint8_t *into = static_cast<uint8_t *>(param_value);
    for (cl_uint index = 0u; index < devices; ++index) {
        envelope_.seal(host[index], sizes[index], into);
        into += envelope_.sealed_bytes(sizes[index]);
    }
    return CL_SUCCESS;
}

cl_program OpenClBackend::on_clCreateProgramWithBinary(cl_context context, cl_uint num_devices,
                                                       const cl_device_id *device_list, const size_t *lengths,
                                                       const unsigned char **binaries, cl_int *binary_status,
                                                       cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreateProgramWithBinary");
    cl_int refusal = CL_SUCCESS;
    if (num_devices == 0u || device_list == nullptr || lengths == nullptr || binaries == nullptr)
        refusal = CL_INVALID_VALUE;
    else if (num_devices != 1u || bound_ == nullptr || device_list[0] != bound_->device())
        refusal = CL_INVALID_DEVICE;
    const uint8_t *host = nullptr;
    size_t         host_bytes = 0u;
    if (refusal == CL_SUCCESS &&
        (!envelope_.open(binaries[0], lengths[0], host, host_bytes) || !arguments_.kept(context, device_list[0])))
        refusal = CL_INVALID_BINARY;
    if (refusal != CL_SUCCESS) {
        if (binary_status != nullptr && refusal == CL_INVALID_BINARY) *binary_status = CL_INVALID_BINARY;
        if (errcode_ret != nullptr) *errcode_ret = refusal;
        return nullptr;
    }
    const unsigned char *opened = host;
    cl_int               status = CL_SUCCESS;
    cl_program const     made =
        RealDispatch::on_clCreateProgramWithBinary(context, 1u, device_list, &host_bytes, &opened, &status, errcode_ret);
    if (binary_status != nullptr) *binary_status = status;
    return made;
}

cl_int OpenClBackend::on_clSetKernelExecInfo(cl_kernel kernel, cl_kernel_exec_info param_name, size_t param_value_size,
                                             const void *param_value)
{
    AV_SCOPE("OpenClBackend::on_clSetKernelExecInfo");
    if (param_name == CL_KERNEL_EXEC_INFO_SVM_FINE_GRAIN_SYSTEM) {
        cl_bool wanted = CL_FALSE;
        if (param_value == nullptr || param_value_size != sizeof wanted) return CL_INVALID_VALUE;
        __builtin_memcpy(&wanted, param_value, sizeof wanted);
        if (wanted != CL_FALSE) return CL_INVALID_OPERATION;
        return RealDispatch::on_clSetKernelExecInfo(kernel, param_name, param_value_size, param_value);
    }
    if (param_name != CL_KERNEL_EXEC_INFO_SVM_PTRS) return CL_INVALID_VALUE;
    const size_t count = param_value != nullptr ? param_value_size / sizeof(void *) : 0u;
    if (count > ClKernelArguments::most_pointers ||
        !kernel_arguments_.room_for_pointers(kernel, static_cast<uint32_t>(count)))
        return CL_OUT_OF_HOST_MEMORY;
    const cl_int set = RealDispatch::on_clSetKernelExecInfo(kernel, param_name, param_value_size, param_value);
    if (set != CL_SUCCESS) return set;
    for (uint32_t pointer = 0u; pointer < count; pointer++) {
        uint64_t address = 0u;
        __builtin_memcpy(&address, static_cast<const uint8_t *>(param_value) + pointer * sizeof(void *), sizeof address);
        kernel_arguments_.name_pointer(kernel, pointer, svm_.base_of(address));
    }
    kernel_arguments_.end_pointers(kernel, static_cast<uint32_t>(count));
    free_released_blocks();
    return set;
}

cl_int OpenClBackend::set_kernel_argument(cl_kernel kernel, cl_uint index, size_t size, const void *value,
                                          clproto::HandleKind kind, void *object)
{
    AV_SCOPE("OpenClBackend::set_kernel_argument");
    if (!kernel_arguments_.room_for(kernel, index)) return CL_OUT_OF_HOST_MEMORY;
    const cl_int set = RealDispatch::on_clSetKernelArg(kernel, index, size, value);
    if (set != CL_SUCCESS) return set;
    kernel_arguments_.name(kernel, index, kind, object);
    free_released_blocks();
    return set;
}

cl_int OpenClBackend::on_clSetKernelArgSVMPointer(cl_kernel kernel, cl_uint arg_index, const void *arg_value)
{
    AV_SCOPE("OpenClBackend::on_clSetKernelArgSVMPointer");
    if (!kernel_arguments_.room_for(kernel, arg_index)) return CL_OUT_OF_HOST_MEMORY;
    const cl_int set = RealDispatch::on_clSetKernelArgSVMPointer(kernel, arg_index, arg_value);
    if (set != CL_SUCCESS) return set;
    kernel_arguments_.name_block(kernel, arg_index, svm_.base_of(number_of(arg_value)));
    free_released_blocks();
    return set;
}

// A clone takes its source's argument values, so it names the same objects and holds its own reference on each.
cl_kernel OpenClBackend::on_clCloneKernel(cl_kernel source_kernel, cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCloneKernel");
    cl_kernel const made = RealDispatch::on_clCloneKernel(source_kernel, errcode_ret);
    if (made == nullptr || kernel_arguments_.copy(source_kernel, made)) return made;
    kernel_arguments_.forget(made);
    static_cast<void>(::clReleaseKernel(made));
    if (errcode_ret != nullptr) *errcode_ret = CL_OUT_OF_HOST_MEMORY;
    return nullptr;
}

bool OpenClBackend::declared_argument(cl_kernel kernel, cl_uint index, clproto::KernelArgument &argument)
{
    AV_SCOPE("OpenClBackend::declared_argument");
    cl_program program = nullptr;
    size_t     length = 0u;
    if (::clGetKernelInfo(kernel, CL_KERNEL_PROGRAM, sizeof program, &program, nullptr) != CL_SUCCESS ||
        ::clGetKernelInfo(kernel, CL_KERNEL_FUNCTION_NAME, 0u, nullptr, &length) != CL_SUCCESS || length == 0u ||
        length > GrowableArray<char>::most_values)
        return false;
    GrowableArray<char> name(blocks_, Pool::paged);
    if (name.resize(static_cast<uint32_t>(length), '\0') != Status::ok ||
        ::clGetKernelInfo(kernel, CL_KERNEL_FUNCTION_NAME, length, name.begin(), nullptr) != CL_SUCCESS)
        return false;
    size_t                count = 0u;
    const uint32_t *const module = il_.words(program, count);
    return module != nullptr && argument_kinds_.kind(module, count, name.begin(), index, argument);
}

bool OpenClBackend::shares_with_gl(const GlDisplay &display)
{
    AV_SCOPE("OpenClBackend::shares_with_gl");
    const cl_context_properties named[] = {
        CL_CONTEXT_PLATFORM, reinterpret_cast<cl_context_properties>(bound_->platform()),
        CL_GL_CONTEXT_KHR,   reinterpret_cast<cl_context_properties>(vehicle_.handle()),
        CL_EGL_DISPLAY_KHR,  reinterpret_cast<cl_context_properties>(display.handle()),
        0};
    cl_device_id const      one = static_cast<cl_device_id>(bound_->device());
    cl_int                  made = CL_SUCCESS;
    const HostLifecycleHold hold(lifecycle_);
    if (!hold.held()) return false;
    cl_context const asked = ::clCreateContext(named, 1u, &one, nullptr, nullptr, &made);
    if (asked == nullptr) { AV_UNTESTABLE("no host beside a test here refuses a GL-sharing context; OpenClBackendProbe takes the copy path on one that shares"); return false; }
    // A context that is made says nothing of what it shares: Intel's driver shares the storage a GL object had
    // when it was shared, not the object.
    GlSharingProof proof(vehicle_, object_bytes_);
    const bool     carries = proof.holds(asked, one, lines_);
    static_cast<void>(::clReleaseContext(asked));
    return carries;
}

void *OpenClBackend::acquire_queue()
{
    AV_SCOPE("OpenClBackend::acquire_queue");
    if (queue_ != nullptr) return queue_;
    cl_int made = CL_SUCCESS;
    queue_ = ::clCreateCommandQueueWithProperties(static_cast<cl_context>(context_),
                                                  static_cast<cl_device_id>(bound_->device()), nullptr,
                                                  &made);
    return queue_;
}

// One guest session holds one host context (the ICD opens a session per context), so an import has exactly one
// context it can belong to; with none, or a second beside it, the guest would get a cl_mem of the wrong context.
bool OpenClBackend::imports_into_guest_context() const
{
    AV_SCOPE("OpenClBackend::imports_into_guest_context");
    return context_ != nullptr && handles_.find(number_of(context_), clproto::HandleKind::context) != nullptr &&
           handles_.count_kinds(clproto::HandleKind::context, clproto::HandleKind::context) == 1u;
}

cl_context OpenClBackend::on_clCreateContext(const cl_context_properties *properties, cl_uint num_devices,
                                             const cl_device_id *devices, cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreateContext");
    const HostLifecycleHold hold(lifecycle_);
    if (!hold.held()) {
        if (errcode_ret != nullptr) *errcode_ret = CL_OUT_OF_RESOURCES;
        return nullptr;
    }
    if (gl_ == nullptr) return RealDispatch::on_clCreateContext(properties, num_devices, devices, errcode_ret);
    return gl_->make_context(properties, num_devices, devices, errcode_ret);
}

cl_int OpenClBackend::on_clReleaseContext(cl_context context)
{
    AV_SCOPE("OpenClBackend::on_clReleaseContext");
    const HostLifecycleHold hold(lifecycle_);
    if (!hold.held()) return CL_OUT_OF_RESOURCES;
    return RealDispatch::on_clReleaseContext(context);
}

bool OpenClBackend::knows(uint32_t command_id) const
{
    AV_SCOPE("OpenClBackend::knows");
    return clproto::knows_command(command_id);
}

bool OpenClBackend::run(uint32_t command_id, WireReader &payload, WireWriter &reply,
                        WireArena &arena)
{
    AV_SCOPE("OpenClBackend::run");
    if (command_id != clproto::kCmd_clEnqueueReadBuffer &&
        strncmp(clproto::cmd_id_to_string(command_id), "clGet", 5u) != 0)
        read_ahead_.forget();
    if (!clproto::dispatch_command(*this, command_id, payload, reply, arena)) return false;
    ran_++;
    return true;
}

// A block the guest freed waits only for commands already enqueued, and a buffer a copy holds for the copy: each such
// command signals the session once it has run, so the session is polled again only for one no callback could be set
// on.
bool OpenClBackend::poll()
{
    AV_SCOPE("OpenClBackend::poll");
    uses_.settle();
    free_released_blocks();
    return uses_.polled();
}

void OpenClBackend::gpu_progress(uint64_t &marked, uint64_t &reached) const
{
    AV_SCOPE("OpenClBackend::gpu_progress");
    marked = 0u;
    reached = 0u;
}

bool OpenClBackend::drain(TeardownBudget &budget)
{
    AV_SCOPE("OpenClBackend::drain");
    static_cast<void>(user_events_.fail_pending());
    bool drained = queue_ == nullptr || settled(static_cast<cl_command_queue>(queue_), budget);
    for (uint32_t slot = handles_.next_held(0u); slot != handles_.no_slot; slot = handles_.next_held(slot + 1u)) {
        uint64_t                key = 0u;
        clproto::HandleKind     kind = clproto::HandleKind::platform;
        void *const *const object = handles_.at(slot, key, kind);
        if (kind == clproto::HandleKind::command_queue && object != nullptr && *object != nullptr &&
            !settled(static_cast<cl_command_queue>(*object), budget))
            drained = false;
    }
    if (!uses_.drain(clock_, budget)) drained = false;
    free_released_blocks();
    return drained;
}

bool OpenClBackend::settled(cl_command_queue queue, TeardownBudget &budget)
{
    AV_SCOPE("OpenClBackend::settled");
    return drain_markers_.settle(queue, ran_, clock_, budget);
}

void OpenClBackend::await_batch()
{
    AV_SCOPE("OpenClBackend::await_batch");
}

void OpenClBackend::end_batch()
{
    AV_SCOPE("OpenClBackend::end_batch");
    uses_.settle();
    free_released_blocks();
}

bool OpenClBackend::lose_device()
{
    AV_SCOPE("OpenClBackend::lose_device");
    return false;
}

bool OpenClBackend::lost() const
{
    AV_SCOPE("OpenClBackend::lost");
    return lost_;
}

bool OpenClBackend::adopt(SourceMemory &memory, const BlobRole &role, uint64_t &handle)
{
    AV_SCOPE("OpenClBackend::adopt");
    if (role.is_arena()) return arena_.adopt(memory, role, handle);
    handle = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&memory));
    return memory.pointer() != nullptr;
}

void OpenClBackend::abandon(const SourceMemory &, uint64_t)
{
    AV_SCOPE("OpenClBackend::abandon");
}

void OpenClBackend::unbind_arena(const SourceMemory &memory)
{
    AV_SCOPE("OpenClBackend::unbind_arena");
    arena_.abandon(memory);
}

void OpenClBackend::retire_arena(const SourceMemory &)
{
    AV_SCOPE("OpenClBackend::retire_arena");
}

cl_mem OpenClBackend::on_clCreateBufferWithProperties(cl_context context,
                                                      const cl_mem_properties *properties,
                                                      cl_mem_flags flags, size_t size,
                                                      void *host_ptr, cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreateBufferWithProperties");
    ClBlobBacking backing;
    if (!backing.read(reinterpret_cast<const uint64_t *>(properties))) {
        uint64_t         claimed = 0u;
        const cl_int     admitted = device_memory_.claim(flags, size, claimed);
        if (admitted != CL_SUCCESS) {
            if (errcode_ret != nullptr) *errcode_ret = admitted;
            return nullptr;
        }
        return zeroed_buffer(context, flags, size,
                             kept_mem(::clCreateBufferWithProperties(context, properties, flags, size, host_ptr,
                                                                     errcode_ret),
                                      claimed, errcode_ret),
                             errcode_ret);
    }
    const bool          in_arena = backing.memory() == 0u;
    SourceMemory *const store = in_arena                ? arena_.memory_at(backing.offset())
                                : imported_ != nullptr ? imported_->named(backing.memory())
                                                       : nullptr;
    uint8_t *const at = store == nullptr ? nullptr
                        : in_arena       ? guest_.at(backing.offset(), static_cast<uint64_t>(size))
                                         : store->at(backing.offset(), static_cast<uint64_t>(size));
    if (at == nullptr) {
        if (errcode_ret != nullptr) *errcode_ret = CL_INVALID_VALUE;
        return nullptr;
    }
    const cl_mem_flags over_arena =
        (flags & ~static_cast<cl_mem_flags>(CL_MEM_ALLOC_HOST_PTR | CL_MEM_COPY_HOST_PTR)) |
        static_cast<cl_mem_flags>(CL_MEM_USE_HOST_PTR);
    cl_int made_status = CL_SUCCESS;
    const cl_mem made = ::clCreateBuffer(context, over_arena, size, at, &made_status);
    if (made == nullptr) {
        if (errcode_ret != nullptr) *errcode_ret = made_status;
        return nullptr;
    }
    made_status = sources_.hold(made, *store);
    if (made_status != CL_SUCCESS) {
        static_cast<void>(::clReleaseMemObject(made));
        if (errcode_ret != nullptr) *errcode_ret = made_status;
        return nullptr;
    }
    if (errcode_ret != nullptr) *errcode_ret = CL_SUCCESS;
    return made;
}

void *OpenClBackend::handle_for(clproto::HandleKind kind, uint64_t wire) const
{
    AV_SCOPE("OpenClBackend::handle_for");
    void *const *const held = handles_.find(wire, kind);
    return held != nullptr ? *held : nullptr;
}

bool OpenClBackend::room_for(uint64_t objects)
{
    AV_SCOPE("OpenClBackend::room_for");
    return handles_.make_room(objects) == Status::ok;
}

void OpenClBackend::made(clproto::HandleKind kind, void *object)
{
    AV_SCOPE("OpenClBackend::made");
    if (hold(kind, object) == Status::conflict) lost_ = true;
    if (kind == clproto::HandleKind::context && context_ == nullptr &&
        ::clRetainContext(static_cast<cl_context>(object)) == CL_SUCCESS)
        context_ = object;
}

void OpenClBackend::retained(clproto::HandleKind kind, void *object)
{
    AV_SCOPE("OpenClBackend::retained");
    handles_.retain(number_of(object), kind);
}

void OpenClBackend::released(clproto::HandleKind kind, void *object)
{
    AV_SCOPE("OpenClBackend::released");
    const bool last = handles_.release(number_of(object), kind);
    if (last && kind == clproto::HandleKind::mem && gl_ != nullptr) gl_->forget(static_cast<cl_mem>(object));
    if (!last || kind != clproto::HandleKind::kernel) return;
    kernel_arguments_.forget(static_cast<cl_kernel>(object));
    free_released_blocks();
}

Status OpenClBackend::hold(clproto::HandleKind kind, void *object)
{
    AV_SCOPE("OpenClBackend::hold");
    if (object == nullptr) return Status::ok;
    clproto::HandleKind held = kind;
    if (handles_.find_any(number_of(object), held) != nullptr) return held == kind ? Status::ok : Status::conflict;
    return handles_.remember(number_of(object), kind, 0u, object);
}

Status OpenClBackend::hold_for_share(cl_mem named, uint64_t detail)
{
    AV_SCOPE("OpenClBackend::hold_for_share");
    const Status held = hold(clproto::HandleKind::mem, named);
    if (held != Status::ok) return held;
    uint32_t slot = 0u;
    return shares_.insert(number_of(named), detail, slot);
}

bool OpenClBackend::held_by_share(cl_mem memobj)
{
    AV_SCOPE("OpenClBackend::held_by_share");
    if (shares_.find(number_of(memobj)) == nullptr) return false;
    lines_.write("the guest released or retained memory a share holds; only closing the share lets it go");
    return true;
}

void OpenClBackend::let_go(clproto::HandleKind kind, void *object, uint32_t times)
{
    AV_SCOPE("OpenClBackend::let_go");
    for (uint32_t n = 0u; n < times; n++) {
        switch (kind) {
        case clproto::HandleKind::event: static_cast<void>(on_clReleaseEvent(static_cast<cl_event>(object))); break;
        case clproto::HandleKind::kernel: static_cast<void>(on_clReleaseKernel(static_cast<cl_kernel>(object))); break;
        case clproto::HandleKind::program: static_cast<void>(on_clReleaseProgram(static_cast<cl_program>(object))); break;
        case clproto::HandleKind::sampler: static_cast<void>(on_clReleaseSampler(static_cast<cl_sampler>(object))); break;
        case clproto::HandleKind::mem: static_cast<void>(on_clReleaseMemObject(static_cast<cl_mem>(object))); break;
        case clproto::HandleKind::command_queue:
            static_cast<void>(on_clReleaseCommandQueue(static_cast<cl_command_queue>(object)));
            break;
        case clproto::HandleKind::context: static_cast<void>(on_clReleaseContext(static_cast<cl_context>(object))); break;
        case clproto::HandleKind::device: static_cast<void>(on_clReleaseDevice(static_cast<cl_device_id>(object))); break;
        case clproto::HandleKind::platform: return;
        }
    }
}

cl_int OpenClBackend::on_clGetPlatformIDs(cl_uint num_entries, cl_platform_id *platforms, cl_uint *num_platforms)
{
    AV_SCOPE("OpenClBackend::on_clGetPlatformIDs");
    if ((platforms != nullptr && num_entries == 0u) || (platforms == nullptr && num_platforms == nullptr))
        return CL_INVALID_VALUE;
    const cl_uint available = bound_ != nullptr ? 1u : 0u;
    if (num_platforms != nullptr) *num_platforms = available;
    if (available == 0u) return CL_PLATFORM_NOT_FOUND_KHR;
    if (platforms != nullptr) platforms[0] = static_cast<cl_platform_id>(bound_->platform());
    return CL_SUCCESS;
}

cl_int OpenClBackend::on_clGetDeviceIDs(cl_platform_id platform, cl_device_type device_type, cl_uint num_entries,
                                        cl_device_id *devices, cl_uint *num_devices)
{
    AV_SCOPE("OpenClBackend::on_clGetDeviceIDs");
    if ((devices != nullptr && num_entries == 0u) || (devices == nullptr && num_devices == nullptr))
        return CL_INVALID_VALUE;
    if (bound_ == nullptr || (platform != nullptr && platform != bound_->platform())) return CL_INVALID_PLATFORM;
    const cl_int typed = answers_type(device_type);
    if (num_devices != nullptr) *num_devices = typed == CL_SUCCESS ? 1u : 0u;
    if (typed != CL_SUCCESS) return typed;
    if (devices != nullptr) devices[0] = static_cast<cl_device_id>(bound_->device());
    return CL_SUCCESS;
}

cl_context OpenClBackend::on_clCreateContextFromType(const cl_context_properties *properties,
                                                     cl_device_type device_type, cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreateContextFromType");
    const cl_int refused = bound_ == nullptr ? CL_INVALID_PLATFORM : answers_type(device_type);
    if (refused == CL_SUCCESS) {
        const cl_device_id      device = static_cast<cl_device_id>(bound_->device());
        const HostLifecycleHold hold(lifecycle_);
        if (hold.held()) return RealDispatch::on_clCreateContext(properties, 1u, &device, errcode_ret);
        if (errcode_ret != nullptr) *errcode_ret = CL_OUT_OF_RESOURCES;
        return nullptr;
    }
    if (errcode_ret != nullptr) *errcode_ret = refused;
    return nullptr;
}

cl_int OpenClBackend::answers_type(cl_device_type device_type) const
{
    AV_SCOPE("OpenClBackend::answers_type");
    if (device_type == 0u || (device_type != CL_DEVICE_TYPE_ALL && (device_type & ~defined_types) != 0u))
        return CL_INVALID_DEVICE_TYPE;
    return (device_type & (CL_DEVICE_TYPE_GPU | CL_DEVICE_TYPE_DEFAULT)) != 0u ? CL_SUCCESS : CL_DEVICE_NOT_FOUND;
}

// A leaked backend is forgotten and a new one made in its place, whose event signals start their generations again
// and whose ledger claims start empty: the host still holds this one's event and memory callbacks, so they must signal
// nobody and give back nothing before that happens, while the leaked memory stays charged.
void OpenClBackend::leave_device()
{
    AV_SCOPE("OpenClBackend::leave_device");
    heap_.bind(nullptr, UINT64_MAX);
    binaries_.bind(nullptr);
    events_.shut_down();
    device_memory_.abandon();
}

void OpenClBackend::let_go_of_thread()
{
    AV_SCOPE("OpenClBackend::let_go_of_thread");
}

void OpenClBackend::use_host_ram(ByteLedger *ledger, uint64_t limit)
{
    AV_SCOPE("OpenClBackend::use_host_ram");
    heap_.bind(ledger, limit);
    binaries_.bind(ledger);
    il_.use_host_ram(ledger);
    argument_kinds_.use_host_ram(ledger);
    read_ahead_.use_host_ram(ledger);
    bounced_.use_host_ram(ledger);
    copied_.use_host_ram(ledger);
}

void OpenClBackend::lease_from(SessionLease *)
{
    AV_SCOPE("OpenClBackend::lease_from");
}

void OpenClBackend::shut_down()
{
    AV_SCOPE("OpenClBackend::shut_down");
    stop_pacing();
    drain_markers_.release_all();
    il_.forget();
    il_.release_staging();
    argument_kinds_.release_staging();
    read_ahead_.release_staging();
    bounced_.release_staging();
    copied_.release_staging();
    binaries_.release();
    shares_.clear();
    kernel_arguments_.forget_all();
    uses_.release_all();
    for (void *block = svm_blocks_.any(); block != nullptr; block = svm_blocks_.any()) free_block(block);
    handles_.release_all(release_order, sizeof release_order / sizeof release_order[0],
                         [this](uint64_t, clproto::HandleKind kind, void *object, uint32_t times) {
                             let_go(kind, object, times);
                         });
    svm_.forget_all();
    mapped_.forget_all();
    fresh_.freed(device_memory_.clear());
    fresh_.leave();
    fresh_.release();
    if (queue_ != nullptr) {
        static_cast<void>(::clReleaseCommandQueue(static_cast<cl_command_queue>(queue_)));
        queue_ = nullptr;
    }
    if (context_ != nullptr) static_cast<void>(::clReleaseContext(static_cast<cl_context>(context_)));
    context_ = nullptr;
    events_.shut_down();
    close_vehicle();
    reaches_gl_ = false;
    bound_ = nullptr;
    imported_ = nullptr;
    ran_ = 0u;
    lost_ = false;
}

cl_int OpenClBackend::on_clEnqueueNDRangeKernel(cl_command_queue command_queue, cl_kernel kernel, cl_uint work_dim,
                                                const size_t *global_work_offset, const size_t *global_work_size,
                                                const size_t *local_work_size, cl_uint num_events_in_wait_list,
                                                const cl_event *event_wait_list, cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueNDRangeKernel");
    if (!kernel_arguments_.stage_launch(kernel, uses_)) {
        uses_.abandon();
        return CL_OUT_OF_HOST_MEMORY;
    }
    cl_event     made = nullptr;
    const cl_int launched = enqueued(
        RealDispatch::on_clEnqueueNDRangeKernel(command_queue, kernel, work_dim, global_work_offset, global_work_size,
                                                local_work_size, num_events_in_wait_list, event_wait_list,
                                                tracked(event, made)),
        made, event);
    if (launched == CL_SUCCESS) pace(command_queue);
    return launched;
}

cl_int OpenClBackend::on_clEnqueueTask(cl_command_queue command_queue, cl_kernel kernel,
                                       cl_uint num_events_in_wait_list, const cl_event *event_wait_list,
                                       cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueTask");
    if (!kernel_arguments_.stage_launch(kernel, uses_)) {
        uses_.abandon();
        return CL_OUT_OF_HOST_MEMORY;
    }
    cl_event     made = nullptr;
    const cl_int launched = enqueued(RealDispatch::on_clEnqueueTask(command_queue, kernel, num_events_in_wait_list,
                                                                    event_wait_list, tracked(event, made)),
                                     made, event);
    if (launched == CL_SUCCESS) pace(command_queue);
    return launched;
}

cl_int OpenClBackend::on_clEnqueueSVMMemcpy(cl_command_queue command_queue, cl_bool blocking_copy, void *dst_ptr,
                                            const void *src_ptr, size_t size, cl_uint num_events_in_wait_list,
                                            const cl_event *event_wait_list, cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueSVMMemcpy");
    if (!stage_use(dst_ptr, size) || !stage_use(src_ptr, size)) {
        uses_.abandon();
        return CL_OUT_OF_HOST_MEMORY;
    }
    cl_event made = nullptr;
    return enqueued(::clEnqueueSVMMemcpy(command_queue, blocking_copy, dst_ptr, src_ptr, size, num_events_in_wait_list,
                                         event_wait_list, tracked(event, made)),
                    made, event);
}

cl_int OpenClBackend::on_clEnqueueSVMMemFill(cl_command_queue command_queue, void *svm_ptr, const void *pattern,
                                             size_t pattern_size, size_t size, cl_uint num_events_in_wait_list,
                                             const cl_event *event_wait_list, cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueSVMMemFill");
    if (!stage_use(svm_ptr, size)) return CL_OUT_OF_HOST_MEMORY;
    cl_event made = nullptr;
    return enqueued(::clEnqueueSVMMemFill(command_queue, svm_ptr, pattern, pattern_size, size, num_events_in_wait_list,
                                          event_wait_list, tracked(event, made)),
                    made, event);
}

cl_int OpenClBackend::on_clEnqueueSVMMap(cl_command_queue command_queue, cl_bool blocking_map, cl_map_flags flags,
                                         void *svm_ptr, size_t size, cl_uint num_events_in_wait_list,
                                         const cl_event *event_wait_list, cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueSVMMap");
    if (!stage_use(svm_ptr, size)) return CL_OUT_OF_HOST_MEMORY;
    cl_event made = nullptr;
    return enqueued(::clEnqueueSVMMap(command_queue, blocking_map, flags, svm_ptr, size, num_events_in_wait_list,
                                      event_wait_list, tracked(event, made)),
                    made, event);
}

cl_int OpenClBackend::on_clEnqueueSVMUnmap(cl_command_queue command_queue, void *svm_ptr,
                                           cl_uint num_events_in_wait_list, const cl_event *event_wait_list,
                                           cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueSVMUnmap");
    if (!stage_use(svm_ptr, 0u)) return CL_OUT_OF_HOST_MEMORY;
    cl_event made = nullptr;
    return enqueued(
        ::clEnqueueSVMUnmap(command_queue, svm_ptr, num_events_in_wait_list, event_wait_list, tracked(event, made)),
        made, event);
}

// A command that reaches memory by a raw pointer is a use of the block it lands in, or of every buffer whose mapping
// it lands in - a buffer and a sub-buffer may both be mapped over it - held until the command has run, so an unmap of
// any of them waits for it. Nothing else a pointer may name is the executor's to hold.
bool OpenClBackend::stage_use(const void *pointer, uint64_t bytes)
{
    AV_SCOPE("OpenClBackend::stage_use");
    const uint64_t address = number_of(pointer);
    void *const    block = svm_.base_of(address);
    if (block != nullptr) return uses_.stage(number_of(block), nullptr);
    bool staged = true;
    mapped_.for_each_owner(address, bytes, [this, &staged](uint64_t owner) {
        staged = staged && uses_.stage(owner, reinterpret_cast<cl_mem>(static_cast<uintptr_t>(owner)));
    });
    return staged;
}

// A command with uses staged gets an event of the executor's own, whether or not the guest asked for one.
cl_event *OpenClBackend::tracked(cl_event *event, cl_event &made) const
{
    AV_SCOPE("OpenClBackend::tracked");
    return uses_.staged() ? &made : event;
}

cl_int OpenClBackend::enqueued(cl_int status, cl_event made, cl_event *event)
{
    AV_SCOPE("OpenClBackend::enqueued");
    if (status != CL_SUCCESS) {
        uses_.abandon();
        return status;
    }
    if (!uses_.staged()) return status;
    uses_.commit(made);
    if (event != nullptr) *event = made;
    else if (made != nullptr) static_cast<void>(::clReleaseEvent(made));
    return status;
}

cl_int OpenClBackend::on_clFlush(cl_command_queue command_queue)
{
    AV_SCOPE("OpenClBackend::on_clFlush");
    const cl_int flushed = RealDispatch::on_clFlush(command_queue);
    if (command_queue == paced_queue_) pacer_.flushed();
    look_at_marker();
    return flushed;
}

cl_int OpenClBackend::on_clFinish(cl_command_queue command_queue)
{
    AV_SCOPE("OpenClBackend::on_clFinish");
    const cl_int finished = RealDispatch::on_clFinish(command_queue);
    if (command_queue == paced_queue_) pacer_.flushed();
    look_at_marker();
    return finished;
}

void OpenClBackend::pace(cl_command_queue queue)
{
    AV_SCOPE("OpenClBackend::pace");
    look_at_marker();
    if (queue != paced_queue_) {
        if (paced_queue_ != nullptr) {
            static_cast<void>(::clFlush(static_cast<cl_command_queue>(paced_queue_)));
            static_cast<void>(::clReleaseCommandQueue(static_cast<cl_command_queue>(paced_queue_)));
        }
        pacer_.flushed();
        paced_queue_ = ::clRetainCommandQueue(queue) == CL_SUCCESS ? queue : nullptr;
    }
    if (!pacer_.kernel()) return;
    cl_event marker = nullptr;
    if (!pacer_.timing() && ::clEnqueueMarkerWithWaitList(queue, 0u, nullptr, &marker) == CL_SUCCESS) {
        marker_ = marker;
        pacer_.time_from(clock_.now_nanoseconds());
    }
    static_cast<void>(::clFlush(queue));
    pacer_.flushed();
}

void OpenClBackend::look_at_marker()
{
    AV_SCOPE("OpenClBackend::look_at_marker");
    if (marker_ == nullptr) return;
    cl_int status = CL_QUEUED;
    if (::clGetEventInfo(static_cast<cl_event>(marker_), CL_EVENT_COMMAND_EXECUTION_STATUS, sizeof status, &status,
                         nullptr) == CL_SUCCESS &&
        status > CL_COMPLETE)
        return;
    pacer_.timed(clock_.now_nanoseconds());
    static_cast<void>(::clReleaseEvent(static_cast<cl_event>(marker_)));
    marker_ = nullptr;
}

void OpenClBackend::stop_pacing()
{
    AV_SCOPE("OpenClBackend::stop_pacing");
    if (marker_ != nullptr) static_cast<void>(::clReleaseEvent(static_cast<cl_event>(marker_)));
    if (paced_queue_ != nullptr) static_cast<void>(::clReleaseCommandQueue(static_cast<cl_command_queue>(paced_queue_)));
    marker_ = nullptr;
    paced_queue_ = nullptr;
    pacer_ = KernelPacer();
    transfers_.stop();
}

uint64_t OpenClBackend::ran() const
{
    AV_SCOPE("OpenClBackend::ran");
    return ran_;
}

void *OpenClBackend::svm_for(uint64_t address, uint64_t bytes) const
{
    AV_SCOPE("OpenClBackend::svm_for");
    return svm_.resolve(address, bytes);
}

void *OpenClBackend::mapping_for(uint64_t address, uint64_t bytes) const
{
    AV_SCOPE("OpenClBackend::mapping_for");
    return mapped_.resolve(address, bytes);
}

void *OpenClBackend::on_clSVMAlloc(cl_context context, cl_svm_mem_flags flags, size_t size,
                                   cl_uint alignment)
{
    AV_SCOPE("OpenClBackend::on_clSVMAlloc");
    if (svm_.make_room() != Status::ok || svm_blocks_.make_room() != Status::ok) return nullptr;
    // The guest reads the cap as the device's largest allocation, and a block above that is refused whatever the
    // host's RAM could spare: the host's driver judges by its own, larger, figure.
    if (size > device_memory_.advertised()) return nullptr;
    uint64_t claimed = 0u;
    if (device_memory_.claim(CL_MEM_ALLOC_HOST_PTR, size, claimed) != CL_SUCCESS) return nullptr;
    void *const allocated = ::clSVMAlloc(context, flags, size, alignment);
    if (allocated == nullptr) {
        device_memory_.unclaim(claimed);
        return nullptr;
    }
    if (!svm_blocks_.keep(context, allocated)) {
        device_memory_.unclaim(claimed);
        ::clSVMFree(context, allocated);
        return nullptr;
    }
    if (svm_.remember(allocated, static_cast<uint64_t>(size), 0u) != Status::ok) { AV_UNTESTABLE("room was made above, and no host allocates no bytes or past the end of the address space");
        device_memory_.unclaim(claimed);
        svm_blocks_.free(allocated);
        return nullptr;
    }
    if (!device_memory_.keep_svm(allocated, claimed) ||
        (bound_ != nullptr &&
         !fresh_.zero_svm(context, static_cast<cl_device_id>(bound_->device()), allocated, size))) {
        device_memory_.forget_svm(allocated);
        static_cast<void>(svm_.forget(allocated, 0u));
        if (svm_blocks_.let_go(allocated)) svm_blocks_.free(allocated);
        return nullptr;
    }
    return allocated;
}

// The context the guest names is not the one the block is freed through: ClSvmBlocks holds the one that allocated it.
// clSVMFree does not wait for the commands that use the block, so a block still in use is freed once they have run.
void OpenClBackend::on_clSVMFree(cl_context, void *svm_pointer)
{
    AV_SCOPE("OpenClBackend::on_clSVMFree");
    if (!svm_.forget(svm_pointer, 0u) || !svm_blocks_.let_go(svm_pointer)) return;
    free_block(svm_pointer);
}

void OpenClBackend::free_released_blocks()
{
    AV_SCOPE("OpenClBackend::free_released_blocks");
    svm_blocks_.for_each_let_go([this](void *block) {
        if (!svm_blocks_.held(block)) free_block(block);
        else uses_.watch(number_of(block));
    });
}

void OpenClBackend::free_block(void *block)
{
    AV_SCOPE("OpenClBackend::free_block");
    fresh_.freed(device_memory_.forget_svm(block));
    svm_blocks_.free(block);
}

cl_mem OpenClBackend::kept_mem(cl_mem made, uint64_t claimed, cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::kept_mem");
    if (made == nullptr) {
        device_memory_.unclaim(claimed);
        return nullptr;
    }
    if (device_memory_.keep(made, claimed)) return made;
    static_cast<void>(::clReleaseMemObject(made));
    if (errcode_ret != nullptr) *errcode_ret = CL_OUT_OF_HOST_MEMORY;
    return nullptr;
}

cl_mem OpenClBackend::zeroed_buffer(cl_context context, cl_mem_flags flags, uint64_t bytes, cl_mem made,
                                    cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::zeroed_buffer");
    constexpr cl_mem_flags filled = CL_MEM_USE_HOST_PTR | CL_MEM_COPY_HOST_PTR;
    if (made == nullptr || bound_ == nullptr || (flags & filled) != 0u) return made;
    if (fresh_.zero_buffer(context, static_cast<cl_device_id>(bound_->device()), made, bytes)) return made;
    static_cast<void>(on_clReleaseMemObject(made));
    if (errcode_ret != nullptr) *errcode_ret = CL_OUT_OF_RESOURCES;
    return nullptr;
}

cl_mem OpenClBackend::zeroed_image(cl_context context, cl_mem_flags flags, cl_mem made, cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::zeroed_image");
    constexpr cl_mem_flags filled = CL_MEM_USE_HOST_PTR | CL_MEM_COPY_HOST_PTR;
    if (made == nullptr || bound_ == nullptr || (flags & filled) != 0u) return made;
    if (fresh_.zero_image(context, static_cast<cl_device_id>(bound_->device()), made)) return made;
    static_cast<void>(on_clReleaseMemObject(made));
    if (errcode_ret != nullptr) *errcode_ret = CL_OUT_OF_RESOURCES;
    return nullptr;
}

cl_mem OpenClBackend::on_clCreateBuffer(cl_context context, cl_mem_flags flags, size_t size, void *host_ptr,
                                        cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreateBuffer");
    uint64_t     claimed = 0u;
    const cl_int admitted = device_memory_.claim(flags, size, claimed);
    if (admitted != CL_SUCCESS) {
        if (errcode_ret != nullptr) *errcode_ret = admitted;
        return nullptr;
    }
    return zeroed_buffer(context, flags, size,
                         kept_mem(RealDispatch::on_clCreateBuffer(context, flags, size, host_ptr, errcode_ret),
                                  claimed, errcode_ret),
                         errcode_ret);
}

cl_mem OpenClBackend::on_clCreateImage(cl_context context, cl_mem_flags flags, const cl_image_format *image_format,
                                       const cl_image_desc *image_desc, void *host_ptr, cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreateImage");
    uint64_t     claimed = 0u;
    const cl_int admitted = device_memory_.claim(flags, ClImageBytes(image_format, image_desc).bytes(), claimed);
    if (admitted != CL_SUCCESS) {
        if (errcode_ret != nullptr) *errcode_ret = admitted;
        return nullptr;
    }
    return zeroed_image(context, flags,
                        kept_mem(RealDispatch::on_clCreateImage(context, flags, image_format, image_desc, host_ptr,
                                                                errcode_ret),
                                 claimed, errcode_ret),
                        errcode_ret);
}

cl_mem OpenClBackend::on_clCreateImageWithProperties(cl_context context, const cl_mem_properties *properties,
                                                     cl_mem_flags flags, const cl_image_format *image_format,
                                                     const cl_image_desc *image_desc, void *host_ptr,
                                                     cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreateImageWithProperties");
    uint64_t     claimed = 0u;
    const cl_int admitted = device_memory_.claim(flags, ClImageBytes(image_format, image_desc).bytes(), claimed);
    if (admitted != CL_SUCCESS) {
        if (errcode_ret != nullptr) *errcode_ret = admitted;
        return nullptr;
    }
    return zeroed_image(context, flags,
                        kept_mem(RealDispatch::on_clCreateImageWithProperties(context, properties, flags,
                                                                              image_format, image_desc, host_ptr,
                                                                              errcode_ret),
                                 claimed, errcode_ret),
                        errcode_ret);
}

cl_mem OpenClBackend::on_clCreateImage2D(cl_context context, cl_mem_flags flags, const cl_image_format *image_format,
                                         size_t image_width, size_t image_height, size_t image_row_pitch,
                                         void *host_ptr, cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreateImage2D");
    cl_image_desc described = {};
    described.image_type = CL_MEM_OBJECT_IMAGE2D;
    described.image_width = image_width;
    described.image_height = image_height;
    uint64_t     claimed = 0u;
    const cl_int admitted = device_memory_.claim(flags, ClImageBytes(image_format, &described).bytes(), claimed);
    if (admitted != CL_SUCCESS) {
        if (errcode_ret != nullptr) *errcode_ret = admitted;
        return nullptr;
    }
    return zeroed_image(context, flags,
                        kept_mem(RealDispatch::on_clCreateImage2D(context, flags, image_format, image_width,
                                                                  image_height, image_row_pitch, host_ptr,
                                                                  errcode_ret),
                                 claimed, errcode_ret),
                        errcode_ret);
}

cl_mem OpenClBackend::on_clCreateImage3D(cl_context context, cl_mem_flags flags, const cl_image_format *image_format,
                                         size_t image_width, size_t image_height, size_t image_depth,
                                         size_t image_row_pitch, size_t image_slice_pitch, void *host_ptr,
                                         cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreateImage3D");
    cl_image_desc described = {};
    described.image_type = CL_MEM_OBJECT_IMAGE3D;
    described.image_width = image_width;
    described.image_height = image_height;
    described.image_depth = image_depth;
    uint64_t     claimed = 0u;
    const cl_int admitted = device_memory_.claim(flags, ClImageBytes(image_format, &described).bytes(), claimed);
    if (admitted != CL_SUCCESS) {
        if (errcode_ret != nullptr) *errcode_ret = admitted;
        return nullptr;
    }
    return zeroed_image(context, flags,
                        kept_mem(RealDispatch::on_clCreateImage3D(context, flags, image_format, image_width,
                                                                  image_height, image_depth, image_row_pitch,
                                                                  image_slice_pitch, host_ptr, errcode_ret),
                                 claimed, errcode_ret),
                        errcode_ret);
}

cl_mem OpenClBackend::on_clCreatePipe(cl_context context, cl_mem_flags flags, cl_uint pipe_packet_size,
                                      cl_uint pipe_max_packets, const cl_pipe_properties *properties,
                                      cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreatePipe");
    uint64_t     claimed = 0u;
    const cl_int admitted = device_memory_.claim(flags, uint64_t{pipe_packet_size} * pipe_max_packets, claimed);
    if (admitted != CL_SUCCESS) {
        if (errcode_ret != nullptr) *errcode_ret = admitted;
        return nullptr;
    }
    return kept_mem(RealDispatch::on_clCreatePipe(context, flags, pipe_packet_size, pipe_max_packets, properties,
                                                  errcode_ret),
                    claimed, errcode_ret);
}

cl_int OpenClBackend::on_clRetainMemObject(cl_mem memobj)
{
    AV_SCOPE("OpenClBackend::on_clRetainMemObject");
    if (held_by_share(memobj)) return CL_INVALID_MEM_OBJECT;
    return RealDispatch::on_clRetainMemObject(memobj);
}

cl_int OpenClBackend::on_clReleaseMemObject(cl_mem memobj)
{
    AV_SCOPE("OpenClBackend::on_clReleaseMemObject");
    if (held_by_share(memobj)) return CL_INVALID_MEM_OBJECT;
    forget_memory(memobj);
    return RealDispatch::on_clReleaseMemObject(memobj);
}

// Whichever owner lets a memory object go - the guest, or the share holding an import - drops at once the host
// addresses its maps answered, which a copy would otherwise still resolve into the memory behind them. Its
// ledger claim is not this owner's to give back: the driver frees the memory when its own references are gone too,
// and ClDeviceMemory gives the claim back then.
void OpenClBackend::forget_memory(cl_mem memobj)
{
    AV_SCOPE("OpenClBackend::forget_memory");
    static_cast<void>(mapped_.forget_owned(number_of(memobj)));
}

void *OpenClBackend::on_clEnqueueMapBuffer(cl_command_queue command_queue, cl_mem buffer,
                                           cl_bool blocking_map, cl_map_flags map_flags,
                                           size_t offset, size_t size,
                                           cl_uint num_events_in_wait_list,
                                           const cl_event *event_wait_list, cl_event *event,
                                           cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueMapBuffer");
    if (mapped_.make_room() != Status::ok) {
        if (errcode_ret != nullptr) *errcode_ret = CL_OUT_OF_HOST_MEMORY;
        return nullptr;
    }
    void *const mapped =
        ::clEnqueueMapBuffer(command_queue, buffer, blocking_map, map_flags, offset, size,
                             num_events_in_wait_list, event_wait_list, event, errcode_ret);
    if (mapped == nullptr) return nullptr;
    if (mapped_.share(mapped, static_cast<uint64_t>(size),
                         static_cast<uint64_t>(reinterpret_cast<uintptr_t>(buffer))) != Status::ok) { AV_UNTESTABLE("room was made above, and no host maps no bytes or past the end of the address space");
        static_cast<void>(::clEnqueueUnmapMemObject(command_queue, buffer, mapped, 0u, nullptr,
                                                    nullptr));
        if (errcode_ret != nullptr) *errcode_ret = CL_INVALID_VALUE;
        return nullptr;
    }
    return mapped;
}

// Only a pointer a map of this buffer answered may be unmapped through it: the decoder resolves any address inside
// any mapping, and the copies an unmap waits for are those of the buffer that owns the mapping. No buffer at all is
// the driver's to refuse, as CL_INVALID_MEM_OBJECT. An unmap may run ahead of a copy another queue made through the
// mapping, so it waits for every copy through the buffer's mappings still to run.
cl_int OpenClBackend::on_clEnqueueUnmapMemObject(cl_command_queue command_queue, cl_mem memobj,
                                                 void *mapped_ptr, cl_uint num_events_in_wait_list,
                                                 const cl_event *event_wait_list, cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueUnmapMemObject");
    if (memobj != nullptr && !mapped_.starts(mapped_ptr, number_of(memobj))) return CL_INVALID_VALUE;
    uses_.settle();
    cl_uint         waits = 0u;
    const cl_event *wait_list = nullptr;
    const Status    joined =
        uses_.behind(number_of(memobj), num_events_in_wait_list, event_wait_list, waits, wait_list);
    if (joined != Status::ok) return joined == Status::no_memory ? CL_OUT_OF_HOST_MEMORY : CL_OUT_OF_RESOURCES;
    const cl_int unmapped = ::clEnqueueUnmapMemObject(command_queue, memobj, mapped_ptr, waits, wait_list, event);
    if (unmapped == CL_SUCCESS) static_cast<void>(mapped_.forget(mapped_ptr, number_of(memobj)));
    return unmapped;
}

cl_int OpenClBackend::on_clEnqueueReadBuffer(cl_command_queue command_queue, cl_mem buffer, cl_bool blocking_read,
                                             size_t offset, size_t size, void *ptr, cl_uint num_events_in_wait_list,
                                             const cl_event *event_wait_list, cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueReadBuffer");
    static_cast<void>(blocking_read);
    if (ptr == nullptr || !ClBufferBounds(buffer).range_inside(offset, size)) return CL_INVALID_VALUE;
    cl_int served = CL_SUCCESS;
    if (num_events_in_wait_list == 0u && event == nullptr && !guest_.holds(ptr) &&
        read_ahead_.read(command_queue, buffer, offset, size, ptr, served))
        return served;
    return RealDispatch::on_clEnqueueReadBuffer(command_queue, buffer, CL_TRUE, offset, size, ptr,
                                                num_events_in_wait_list, event_wait_list, event);
}

cl_int OpenClBackend::on_clEnqueueReadImage(cl_command_queue command_queue, cl_mem image, cl_bool blocking_read,
                                            const size_t *origin, const size_t *region, size_t row_pitch,
                                            size_t slice_pitch, void *ptr, cl_uint num_events_in_wait_list,
                                            const cl_event *event_wait_list, cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueReadImage");
    static_cast<void>(blocking_read);
    return RealDispatch::on_clEnqueueReadImage(command_queue, image, CL_TRUE, origin, region, row_pitch,
                                               slice_pitch, ptr, num_events_in_wait_list, event_wait_list, event);
}

cl_int OpenClBackend::on_clEnqueueReadBufferRect(
    cl_command_queue command_queue, cl_mem buffer, cl_bool blocking_read, const size_t *buffer_origin,
    const size_t *host_origin, const size_t *region, size_t buffer_row_pitch, size_t buffer_slice_pitch,
    size_t host_row_pitch, size_t host_slice_pitch, void *ptr, cl_uint num_events_in_wait_list,
    const cl_event *event_wait_list, cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueReadBufferRect");
    static_cast<void>(blocking_read);
    if (!ClBufferBounds(buffer).rect_inside(buffer_origin, region, buffer_row_pitch, buffer_slice_pitch))
        return CL_INVALID_VALUE;
    const bool into_arena = guest_.holds(ptr);
    if (!into_arena || !bounced_.bounces()) {
        const cl_int direct = RealDispatch::on_clEnqueueReadBufferRect(
            command_queue, buffer, CL_TRUE, buffer_origin, host_origin, region, buffer_row_pitch,
            buffer_slice_pitch, host_row_pitch, host_slice_pitch, ptr, num_events_in_wait_list, event_wait_list,
            event);
        if (!into_arena || !bounced_.refusal(direct)) return direct;
    }
    return bounced_.read(command_queue, buffer, buffer_origin, host_origin, region, buffer_row_pitch,
                         buffer_slice_pitch, host_row_pitch, host_slice_pitch, ptr, num_events_in_wait_list,
                         event_wait_list, event);
}

cl_int OpenClBackend::on_clEnqueueWriteBuffer(cl_command_queue command_queue, cl_mem buffer,
                                              cl_bool blocking_write, size_t offset, size_t size,
                                              const void *ptr, cl_uint num_events_in_wait_list,
                                              const cl_event *event_wait_list, cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueWriteBuffer");
    if (ptr == nullptr || !ClBufferBounds(buffer).range_inside(offset, size)) return CL_INVALID_VALUE;
    if (blocking_write != CL_TRUE && num_events_in_wait_list != 0u) {
        cl_context context = nullptr;
        if (::clGetCommandQueueInfo(command_queue, CL_QUEUE_CONTEXT, sizeof context, &context, nullptr) != CL_SUCCESS)
            return CL_INVALID_COMMAND_QUEUE;
        cl_int       made = CL_SUCCESS;
        cl_mem const staged = device_memory_.staged_copy(context, size, ptr, made);
        if (staged == nullptr) return made;
        const cl_int copied = ::clEnqueueCopyBuffer(command_queue, staged, buffer, 0u, offset, size,
                                                  num_events_in_wait_list, event_wait_list, event);
        ::clReleaseMemObject(staged);
        return copied;
    }
    return RealDispatch::on_clEnqueueWriteBuffer(command_queue, buffer, CL_TRUE, offset, size, ptr,
                                                 num_events_in_wait_list, event_wait_list, event);
}

cl_int OpenClBackend::on_clEnqueueWriteImage(cl_command_queue command_queue, cl_mem image,
                                             cl_bool blocking_write, const size_t *origin,
                                             const size_t *region, size_t input_row_pitch,
                                             size_t input_slice_pitch, const void *ptr,
                                             cl_uint num_events_in_wait_list,
                                             const cl_event *event_wait_list, cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueWriteImage");
    static_cast<void>(blocking_write);
    return RealDispatch::on_clEnqueueWriteImage(command_queue, image, CL_TRUE, origin, region,
                                                input_row_pitch, input_slice_pitch, ptr,
                                                num_events_in_wait_list, event_wait_list, event);
}

cl_int OpenClBackend::on_clEnqueueWriteBufferRect(
    cl_command_queue command_queue, cl_mem buffer, cl_bool blocking_write, const size_t *buffer_origin,
    const size_t *host_origin, const size_t *region, size_t buffer_row_pitch, size_t buffer_slice_pitch,
    size_t host_row_pitch, size_t host_slice_pitch, const void *ptr, cl_uint num_events_in_wait_list,
    const cl_event *event_wait_list, cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueWriteBufferRect");
    static_cast<void>(blocking_write);
    if (!ClBufferBounds(buffer).rect_inside(buffer_origin, region, buffer_row_pitch, buffer_slice_pitch))
        return CL_INVALID_VALUE;
    return RealDispatch::on_clEnqueueWriteBufferRect(
        command_queue, buffer, CL_TRUE, buffer_origin, host_origin, region, buffer_row_pitch,
        buffer_slice_pitch, host_row_pitch, host_slice_pitch, ptr, num_events_in_wait_list,
        event_wait_list, event);
}

cl_int OpenClBackend::on_clEnqueueCopyBuffer(cl_command_queue command_queue, cl_mem src_buffer, cl_mem dst_buffer,
                                              size_t src_offset, size_t dst_offset, size_t size,
                                              cl_uint num_events_in_wait_list, const cl_event *event_wait_list,
                                              cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueCopyBuffer");
    if (!ClBufferBounds(src_buffer).range_inside(src_offset, size) ||
        !ClBufferBounds(dst_buffer).range_inside(dst_offset, size))
        return CL_INVALID_VALUE;
    const cl_int enqueued = RealDispatch::on_clEnqueueCopyBuffer(command_queue, src_buffer, dst_buffer, src_offset,
                                                                  dst_offset, size, num_events_in_wait_list,
                                                                  event_wait_list, event);
    if (enqueued == CL_SUCCESS) transfers_.transferred(command_queue, size);
    return enqueued;
}

cl_int OpenClBackend::on_clEnqueueCopyBufferRect(cl_command_queue command_queue, cl_mem src_buffer, cl_mem dst_buffer,
                                                 const size_t *src_origin, const size_t *dst_origin,
                                                 const size_t *region, size_t src_row_pitch, size_t src_slice_pitch,
                                                 size_t dst_row_pitch, size_t dst_slice_pitch,
                                                 cl_uint num_events_in_wait_list, const cl_event *event_wait_list,
                                                 cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueCopyBufferRect");
    if (!ClBufferBounds(src_buffer).rect_inside(src_origin, region, src_row_pitch, src_slice_pitch) ||
        !ClBufferBounds(dst_buffer).rect_inside(dst_origin, region, dst_row_pitch, dst_slice_pitch))
        return CL_INVALID_VALUE;
    const cl_int enqueued = RealDispatch::on_clEnqueueCopyBufferRect(
        command_queue, src_buffer, dst_buffer, src_origin, dst_origin, region, src_row_pitch, src_slice_pitch,
        dst_row_pitch, dst_slice_pitch, num_events_in_wait_list, event_wait_list, event);
    if (enqueued == CL_SUCCESS) transfers_.transferred(command_queue, region[0] * region[1] * region[2]);
    return enqueued;
}

cl_int OpenClBackend::on_clEnqueueFillBuffer(cl_command_queue command_queue, cl_mem buffer, const void *pattern,
                                             size_t pattern_size, size_t offset, size_t size,
                                             cl_uint num_events_in_wait_list, const cl_event *event_wait_list,
                                             cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueFillBuffer");
    if (pattern == nullptr || !ClBufferBounds(buffer).range_inside(offset, size)) return CL_INVALID_VALUE;
    const cl_int enqueued = RealDispatch::on_clEnqueueFillBuffer(command_queue, buffer, pattern, pattern_size, offset,
                                                                  size, num_events_in_wait_list, event_wait_list,
                                                                  event);
    if (enqueued == CL_SUCCESS) transfers_.transferred(command_queue, size);
    return enqueued;
}

cl_sampler OpenClBackend::on_clCreateSamplerWithProperties(cl_context context,
                                                           const cl_sampler_properties *sampler_properties,
                                                           cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreateSamplerWithProperties");
    if (context == nullptr || !ClSamplerArguments(sampler_properties).valid()) {
        if (errcode_ret != nullptr) *errcode_ret = context == nullptr ? CL_INVALID_CONTEXT : CL_INVALID_VALUE;
        return nullptr;
    }
    return RealDispatch::on_clCreateSamplerWithProperties(context, sampler_properties, errcode_ret);
}

cl_sampler OpenClBackend::on_clCreateSampler(cl_context context, cl_bool normalized_coords,
                                             cl_addressing_mode addressing_mode, cl_filter_mode filter_mode,
                                             cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreateSampler");
    if (context == nullptr || !ClSamplerArguments(normalized_coords, addressing_mode, filter_mode).valid()) {
        if (errcode_ret != nullptr) *errcode_ret = context == nullptr ? CL_INVALID_CONTEXT : CL_INVALID_VALUE;
        return nullptr;
    }
    return RealDispatch::on_clCreateSampler(context, normalized_coords, addressing_mode, filter_mode, errcode_ret);
}

cl_mem OpenClBackend::on_clCreateFromGLBuffer(cl_context context, cl_mem_flags flags, cl_GLuint bufobj,
                                              cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreateFromGLBuffer");
    if (gl_ != nullptr) return gl_->from_buffer(context, flags, bufobj, errcode_ret);
    if (errcode_ret != nullptr) *errcode_ret = CL_INVALID_CONTEXT;
    return nullptr;
}

cl_mem OpenClBackend::on_clCreateFromGLTexture(cl_context context, cl_mem_flags flags, cl_GLenum target,
                                               cl_GLint miplevel, cl_GLuint texture, cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreateFromGLTexture");
    if (gl_ != nullptr) return gl_->from_texture(context, flags, target, miplevel, texture, errcode_ret);
    if (errcode_ret != nullptr) *errcode_ret = CL_INVALID_CONTEXT;
    return nullptr;
}

cl_mem OpenClBackend::on_clCreateFromGLTexture2D(cl_context context, cl_mem_flags flags, cl_GLenum target,
                                                 cl_GLint miplevel, cl_GLuint texture, cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreateFromGLTexture2D");
    return on_clCreateFromGLTexture(context, flags, target, miplevel, texture, errcode_ret);
}

cl_mem OpenClBackend::on_clCreateFromGLTexture3D(cl_context context, cl_mem_flags flags, cl_GLenum target,
                                                 cl_GLint miplevel, cl_GLuint texture, cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreateFromGLTexture3D");
    return on_clCreateFromGLTexture(context, flags, target, miplevel, texture, errcode_ret);
}

cl_mem OpenClBackend::on_clCreateFromGLRenderbuffer(cl_context context, cl_mem_flags flags, cl_GLuint renderbuffer,
                                                    cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreateFromGLRenderbuffer");
    if (gl_ != nullptr) return gl_->from_renderbuffer(context, flags, renderbuffer, errcode_ret);
    if (errcode_ret != nullptr) *errcode_ret = CL_INVALID_CONTEXT;
    return nullptr;
}

cl_int OpenClBackend::on_clGetGLObjectInfo(cl_mem memobj, cl_gl_object_type *gl_object_type,
                                           cl_GLuint *gl_object_name)
{
    AV_SCOPE("OpenClBackend::on_clGetGLObjectInfo");
    if (gl_ == nullptr) return CL_INVALID_GL_OBJECT;
    return gl_->object_info(memobj, gl_object_type, gl_object_name);
}

cl_int OpenClBackend::on_clGetGLTextureInfo(cl_mem memobj, cl_gl_texture_info param_name, size_t param_value_size,
                                            void *param_value, size_t *param_value_size_ret)
{
    AV_SCOPE("OpenClBackend::on_clGetGLTextureInfo");
    if (gl_ == nullptr) return CL_INVALID_GL_OBJECT;
    return gl_->texture_info(memobj, param_name, param_value_size, param_value, param_value_size_ret);
}

cl_int OpenClBackend::on_clEnqueueAcquireGLObjects(cl_command_queue command_queue, cl_uint num_objects,
                                                   const cl_mem *mem_objects, cl_uint num_events_in_wait_list,
                                                   const cl_event *event_wait_list, cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueAcquireGLObjects");
    if (gl_ == nullptr) return CL_INVALID_CONTEXT;
    return gl_->acquire(command_queue, num_objects, mem_objects, num_events_in_wait_list, event_wait_list, event);
}

cl_int OpenClBackend::on_clEnqueueReleaseGLObjects(cl_command_queue command_queue, cl_uint num_objects,
                                                   const cl_mem *mem_objects, cl_uint num_events_in_wait_list,
                                                   const cl_event *event_wait_list, cl_event *event)
{
    AV_SCOPE("OpenClBackend::on_clEnqueueReleaseGLObjects");
    if (gl_ == nullptr) return CL_INVALID_CONTEXT;
    return gl_->release(command_queue, num_objects, mem_objects, num_events_in_wait_list, event_wait_list, event);
}

cl_int OpenClBackend::on_clGetEventInfo(cl_event event, cl_event_info param_name, size_t param_value_size,
                                        void *param_value, size_t *param_value_size_ret)
{
    AV_SCOPE("OpenClBackend::on_clGetEventInfo");
    const cl_int asked =
        RealDispatch::on_clGetEventInfo(event, param_name, param_value_size, param_value, param_value_size_ret);
    if (asked != CL_SUCCESS || param_name != CL_EVENT_COMMAND_EXECUTION_STATUS || param_value == nullptr ||
        param_value_size < sizeof(cl_int) || *static_cast<const cl_int *>(param_value) != CL_QUEUED)
        return asked;
    cl_command_queue queue = nullptr;
    if (::clGetEventInfo(event, CL_EVENT_COMMAND_QUEUE, sizeof queue, &queue, nullptr) == CL_SUCCESS &&
        queue != nullptr)
        static_cast<void>(on_clFlush(queue));
    return asked;
}

cl_event OpenClBackend::on_clCreateUserEvent(cl_context context, cl_int *errcode_ret)
{
    AV_SCOPE("OpenClBackend::on_clCreateUserEvent");
    const cl_event made = RealDispatch::on_clCreateUserEvent(context, errcode_ret);
    user_events_.track(made);
    return made;
}

cl_int OpenClBackend::on_clSetUserEventStatus(cl_event event, cl_int execution_status)
{
    AV_SCOPE("OpenClBackend::on_clSetUserEventStatus");
    const cl_int set = RealDispatch::on_clSetUserEventStatus(event, execution_status);
    if (set == CL_SUCCESS) user_events_.settled(event);
    return set;
}

cl_int OpenClBackend::on_clSetEventCallback(cl_event event, cl_int command_exec_callback_type)
{
    AV_SCOPE("OpenClBackend::on_clSetEventCallback");
    return events_.watch(event, command_exec_callback_type);
}

void OpenClBackend::bind_signal(void (*signal)(void *context), void *context)
{
    AV_SCOPE("OpenClBackend::bind_signal");
    events_.bind(signal, context);
}

bool OpenClBackend::export_object(uint32_t, uint64_t, SharedPayload &payload)
{
    AV_SCOPE("OpenClBackend::export_object");
    payload.drop();
    return false;
}

bool OpenClBackend::import_object(uint32_t kind, const SharedPayload &payload, uint64_t size,
                                  const SharedImageShape &shape, uint64_t into,
                                  uint64_t &wire_handle, uint64_t &detail)
{
    AV_SCOPE("OpenClBackend::import_object");
    wire_handle = 0u;
    detail = 0u;
    const int fd = payload.dma_buf();
    if (kind != AV_SHARED_MEMORY || fd < 0 || size == 0u || into != 0u || !shape.rows()) return false;
    if (!imports_ || !imports_into_guest_context()) return false;
    if (acquire_queue() == nullptr) { AV_UNTESTABLE("no host beside a test here refuses a command queue"); return false; }
    uint32_t memory = 0u, buffer = 0u;
    if (!buffers_.make(fd, size, memory, buffer)) return false;
    cl_int   made = CL_SUCCESS;
    cl_mem const shared =
        ::clCreateFromGLBuffer(static_cast<cl_context>(context_), CL_MEM_READ_WRITE, buffer, &made);
    if (shared == nullptr) { AV_UNTESTABLE("no host beside a test here refuses a buffer it imported itself");
        buffers_.destroy(memory, buffer);
        return false;
    }
    const bool enqueued = ::clEnqueueAcquireGLObjects(static_cast<cl_command_queue>(queue_), 1u, &shared, 0u, nullptr, nullptr) == CL_SUCCESS;
    const bool taken = enqueued && queue_wait_.through(static_cast<cl_command_queue>(queue_), shared_object_nanoseconds);
    cl_mem const named = taken ? image_over(shared, shape) : nullptr;
    const uint64_t answered = (uint64_t{buffer} << 32u) | memory;
    if (!taken || hold_for_share(named, answered) != Status::ok) { AV_UNTESTABLE("the acquire above, and a table that cannot grow");
        cl_mem const held = named != nullptr ? named : shared;
        static_cast<void>(handles_.release(number_of(held), clproto::HandleKind::mem));
        static_cast<void>(::clReleaseMemObject(held));
        if (!enqueued || taken) buffers_.destroy(memory, buffer);
        return false;
    }
    wire_handle = reinterpret_cast<uint64_t>(named);
    detail = answered;
    return true;
}

cl_mem OpenClBackend::image_over(cl_mem buffer, const SharedImageShape &shape)
{
    AV_SCOPE("OpenClBackend::image_over");
    const DxgiFormat format(shape.format());
    if (!shape.described() || !format.cl_image_on_host()) return buffer;
    const cl_image_format named = {static_cast<cl_channel_order>(format.cl_order()),
                                   static_cast<cl_channel_type>(format.cl_type())};
    cl_image_desc         described = {};
    described.image_type = CL_MEM_OBJECT_IMAGE2D;
    described.image_width = shape.width();
    described.image_height = shape.height();
    described.image_row_pitch = shape.pitch();
    described.buffer = buffer;
    cl_int       made = CL_SUCCESS;
    cl_mem const image = ::clCreateImage(static_cast<cl_context>(context_), CL_MEM_READ_WRITE, &named, &described,
                                         nullptr, &made);
    if (image == nullptr) {
        lines_.note_hex("a shared texture is opened as bytes, no image over its memory: error",
                      static_cast<uint32_t>(-made), 8u);
        return buffer;
    }
    static_cast<void>(::clReleaseMemObject(buffer));
    return image;
}

void OpenClBackend::release_object(uint32_t, uint64_t wire_handle, uint64_t detail)
{
    AV_SCOPE("OpenClBackend::release_object");
    const auto buffer = static_cast<uint32_t>(detail >> 32u);
    const auto memory = static_cast<uint32_t>(detail);
    cl_mem const named = reinterpret_cast<cl_mem>(wire_handle);
    const uint64_t *const held = shares_.find(number_of(named));
    if (held == nullptr || *held != detail) return;
    static_cast<void>(shares_.erase(number_of(named)));
    static_cast<void>(handles_.release(number_of(named), clproto::HandleKind::mem));
    forget_memory(named);
    cl_mem shared = named;
    cl_mem under = nullptr;
    if (::clGetMemObjectInfo(named, CL_MEM_ASSOCIATED_MEMOBJECT, sizeof under, &under, nullptr) == CL_SUCCESS &&
        under != nullptr) {
        static_cast<void>(::clRetainMemObject(under));
        static_cast<void>(::clReleaseMemObject(named));
        shared = under;
    }
    static_cast<void>(::clEnqueueReleaseGLObjects(static_cast<cl_command_queue>(queue_), 1u, &shared, 0u,
                                                  nullptr, nullptr));
    const bool released = queue_wait_.through(static_cast<cl_command_queue>(queue_), shared_object_nanoseconds);
    static_cast<void>(::clReleaseMemObject(shared));
    if (released) buffers_.destroy(memory, buffer);
}

}
