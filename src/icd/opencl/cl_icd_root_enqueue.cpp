#include "icd/opencl/cl_icd_root.hpp"

#include "core/platform/thread_lock.hpp"
#include "core/platform/thread_lock_hold.hpp"
#include "core/trace/function_scope.hpp"
#include "icd/common/sliced_wait.hpp"
#include "icd/opencl/cl_image_region.hpp"
#include "icd/opencl/cl_mem_flags.hpp"
#include "icd/opencl/cl_transfer_chunks.hpp"
#include "icd/opencl/mapped_region.hpp"
#include "icd/opencl/unanswered_transport.hpp"
#include "proto/generated/opencl/cl_dispatch_client.h"

namespace av::clicd {

namespace {

void report_error(cl_int *error, cl_int value)
{
    AV_SCOPE("report_error");
    if (error != nullptr) *error = value;
}

constexpr size_t fill_colour_bytes = 16u;

// The event watcher's notification for the marker an SVM free waits behind; the C callback has nowhere else to put
// the command.
void CL_CALLBACK svm_free_due(cl_event, cl_int status, void *command)
{
    AV_SCOPE("svm_free_due");
    static_cast<ClSvmFree *>(command)->complete(status);
}

}

cl_int ClIcdRoot::settle(ClientTransport &wire, ClObject &queue, const ClWaitList &waits)
{
    AV_SCOPE("ClIcdRoot::settle");
    GuestClContext *const context = queue.context();
    ClHostNumbers listed_room(memory_);
    uint64_t     *listed = nullptr;
    const cl_int judged_list = wait_list(queue, waits.count(), waits.events(), listed_room, listed);
    if (judged_list != CL_SUCCESS) return judged_list;
    const uint32_t kept = waits.blocks() ? waits.count() : without_unset_user_events(wire, waits, listed);
    if (kept == 0u) return drain_unless_idle(wire, queue);
    const cl_int drained = drain(wire, queue.wire(), context->wakes(), listed, kept);
    return drained != CL_SUCCESS ? drained : drained_queue(wire, queue);
}

uint32_t ClIcdRoot::without_unset_user_events(ClientTransport &wire, const ClWaitList &waits, uint64_t *listed)
{
    AV_SCOPE("ClIcdRoot::without_unset_user_events");
    uint32_t kept = 0u;
    for (cl_uint index = 0u; index < waits.count(); ++index) {
        ClObject *const named = judged(waits.events()[index], ClObject::Kind::event);
        const bool      user = named != nullptr && named->parent() != nullptr &&
                          named->parent()->kind() == ClObject::Kind::context;
        cl_int status = CL_COMPLETE;
        if (user && av::clproto::av_clGetEventInfo(wire, listed[index], CL_EVENT_COMMAND_EXECUTION_STATUS,
                                                   sizeof status, &status, nullptr) == CL_SUCCESS &&
            status > CL_COMPLETE) {
            refusals_.note_ran_ahead_of_user_event();
            continue;
        }
        listed[kept++] = listed[index];
    }
    return kept;
}

void ClIcdRoot::hand_over(ClientTransport &wire, ClObject &queue, uint64_t produced, cl_event *event)
{
    AV_SCOPE("ClIcdRoot::hand_over");
    if (event != nullptr) {
        *event = static_cast<cl_event>(wrap(wire, ClObject::Kind::event, produced, queue.context(), &queue, nullptr));
        return;
    }
    static_cast<void>(av::clproto::av_clReleaseEvent(wire, produced));
}

cl_int ClIcdRoot::enqueue_task(cl_command_queue queue, cl_kernel kernel, cl_event *event, const ClWaitList &waits)
{
    AV_SCOPE("ClIcdRoot::enqueue_task");
    const size_t one = 1u;
    return enqueue_kernel(queue, kernel, 1u, nullptr, &one, &one, event, waits);
}

cl_int ClIcdRoot::enqueue_event_marker(cl_command_queue queue, cl_event *event)
{
    AV_SCOPE("ClIcdRoot::enqueue_event_marker");
    if (judged(queue, ClObject::Kind::command_queue) == nullptr) return CL_INVALID_COMMAND_QUEUE;
    if (event == nullptr) return CL_INVALID_VALUE;
    return enqueue_marker(queue, 0u, nullptr, event);
}

cl_int ClIcdRoot::enqueue_wait_for_events(cl_command_queue queue, cl_uint count, const cl_event *events)
{
    AV_SCOPE("ClIcdRoot::enqueue_wait_for_events");
    if (judged(queue, ClObject::Kind::command_queue) == nullptr) return CL_INVALID_COMMAND_QUEUE;
    if (count == 0u || events == nullptr) return CL_INVALID_VALUE;
    return enqueue_barrier(queue, count, events, nullptr);
}

cl_int ClIcdRoot::enqueue_copy_image_to_buffer(cl_command_queue queue, cl_mem image, cl_mem buffer,
                                               const size_t *origin, const size_t *region, size_t offset,
                                               cl_event *event, const ClWaitList &waits)
{
    AV_SCOPE("ClIcdRoot::enqueue_copy_image_to_buffer");
    ClObject *const held = busied(queue);
    if (held == nullptr) return CL_INVALID_COMMAND_QUEUE;
    if (wire_of(*held) == nullptr) return CL_OUT_OF_RESOURCES;
    ClObject *const source = judged(image, ClObject::Kind::mem);
    ClObject *const target = judged(buffer, ClObject::Kind::mem);
    if (source == nullptr || target == nullptr) return CL_INVALID_MEM_OBJECT;
    {
        const cl_int moved = bring(*held, source, target);
        if (moved != CL_SUCCESS) return moved;
    }
    if (source->context() != held->context() || target->context() != held->context()) return CL_INVALID_CONTEXT;
    if (origin == nullptr || region == nullptr) return CL_INVALID_VALUE;
    if (source->extent().shape() == ClMemExtent::Shape::buffer ||
        target->extent().shape() == ClMemExtent::Shape::image)
        return CL_INVALID_MEM_OBJECT;
    {
        const cl_int in_region = source->extent().judge_region(origin, region);
        if (in_region != CL_SUCCESS) return in_region;
        const uint32_t element = source->extent().element_bytes();
        if (element != 0u) {
            const uint64_t volume = static_cast<uint64_t>(region[0]) * region[1] * region[2] * element;
            const cl_int in_buffer = judge_buffer_range(*target, offset, volume);
            if (in_buffer != CL_SUCCESS) return in_buffer;
        }
    }
    ClientTransport *const wire = wire_of(*held);
    if (wire == nullptr) return CL_OUT_OF_RESOURCES;
    ClHostNumbers listed_room(memory_);
    uint64_t     *listed = nullptr;
    const cl_int judged_list = wait_list(*held, waits.count(), waits.events(), listed_room, listed);
    if (judged_list != CL_SUCCESS) return judged_list;
    uint64_t                 produced = 0u;
    icd::UnansweredTransport unanswered(*wire);
    const uint32_t           element = source->extent().element_bytes();
    const bool               layered = source->extent().type() == CL_MEM_OBJECT_IMAGE1D_ARRAY && region[1] > 1u && element != 0u;
    cl_int                   copied = CL_SUCCESS;
    if (!layered) {
        copied = av::clproto::av_clEnqueueCopyImageToBuffer(
            event != nullptr ? *wire : unanswered, held->wire(), source->wire(), target->wire(), origin, region, offset,
            waits.count(), waits.count() != 0u ? listed : nullptr, event != nullptr ? &produced : nullptr);
    } else {
        for (size_t layer = 0u; layer < region[1] && copied == CL_SUCCESS; ++layer) {
            const size_t one_origin[3] = {origin[0], origin[1] + layer, 0u};
            const size_t one_region[3] = {region[0], 1u, 1u};
            const bool   last = layer + 1u == region[1];
            copied = av::clproto::av_clEnqueueCopyImageToBuffer(
                last && event != nullptr ? *wire : unanswered, held->wire(), source->wire(), target->wire(), one_origin,
                one_region, offset + layer * region[0] * element, layer == 0u ? waits.count() : 0u,
                layer == 0u && waits.count() != 0u ? listed : nullptr, last && event != nullptr ? &produced : nullptr);
        }
    }
    if (copied == CL_SUCCESS && event != nullptr) hand_over(*wire, *held, produced, event);
    return copied;
}

cl_int ClIcdRoot::enqueue_copy_buffer_to_image(cl_command_queue queue, cl_mem buffer, cl_mem image, size_t offset,
                                               const size_t *origin, const size_t *region, cl_event *event,
                                               const ClWaitList &waits)
{
    AV_SCOPE("ClIcdRoot::enqueue_copy_buffer_to_image");
    ClObject *const held = busied(queue);
    if (held == nullptr) return CL_INVALID_COMMAND_QUEUE;
    if (wire_of(*held) == nullptr) return CL_OUT_OF_RESOURCES;
    ClObject *const source = judged(buffer, ClObject::Kind::mem);
    ClObject *const target = judged(image, ClObject::Kind::mem);
    if (source == nullptr || target == nullptr) return CL_INVALID_MEM_OBJECT;
    {
        const cl_int moved = bring(*held, source, target);
        if (moved != CL_SUCCESS) return moved;
    }
    if (source->context() != held->context() || target->context() != held->context()) return CL_INVALID_CONTEXT;
    if (origin == nullptr || region == nullptr) return CL_INVALID_VALUE;
    if (source->extent().shape() == ClMemExtent::Shape::image ||
        target->extent().shape() == ClMemExtent::Shape::buffer)
        return CL_INVALID_MEM_OBJECT;
    {
        const cl_int in_region = target->extent().judge_region(origin, region);
        if (in_region != CL_SUCCESS) return in_region;
        const uint32_t element = target->extent().element_bytes();
        if (element != 0u) {
            const uint64_t volume = static_cast<uint64_t>(region[0]) * region[1] * region[2] * element;
            const cl_int in_buffer = judge_buffer_range(*source, offset, volume);
            if (in_buffer != CL_SUCCESS) return in_buffer;
        }
    }
    ClientTransport *const wire = wire_of(*held);
    if (wire == nullptr) return CL_OUT_OF_RESOURCES;
    ClHostNumbers listed_room(memory_);
    uint64_t     *listed = nullptr;
    const cl_int judged_list = wait_list(*held, waits.count(), waits.events(), listed_room, listed);
    if (judged_list != CL_SUCCESS) return judged_list;
    uint64_t                 produced = 0u;
    icd::UnansweredTransport unanswered(*wire);
    const uint32_t           element = target->extent().element_bytes();
    const bool               layered = target->extent().type() == CL_MEM_OBJECT_IMAGE1D_ARRAY && region[1] > 1u && element != 0u;
    cl_int                   copied = CL_SUCCESS;
    if (!layered) {
        copied = av::clproto::av_clEnqueueCopyBufferToImage(
            event != nullptr ? *wire : unanswered, held->wire(), source->wire(), target->wire(), offset, origin, region,
            waits.count(), waits.count() != 0u ? listed : nullptr, event != nullptr ? &produced : nullptr);
    } else {
        for (size_t layer = 0u; layer < region[1] && copied == CL_SUCCESS; ++layer) {
            const size_t one_origin[3] = {origin[0], origin[1] + layer, 0u};
            const size_t one_region[3] = {region[0], 1u, 1u};
            const bool   last = layer + 1u == region[1];
            copied = av::clproto::av_clEnqueueCopyBufferToImage(
                last && event != nullptr ? *wire : unanswered, held->wire(), source->wire(), target->wire(),
                offset + layer * region[0] * element, one_origin, one_region, layer == 0u ? waits.count() : 0u,
                layer == 0u && waits.count() != 0u ? listed : nullptr, last && event != nullptr ? &produced : nullptr);
        }
    }
    if (copied == CL_SUCCESS && event != nullptr) hand_over(*wire, *held, produced, event);
    return copied;
}

cl_int ClIcdRoot::enqueue_fill_image(cl_command_queue queue, cl_mem image, const void *colour, const size_t *origin,
                                     const size_t *region, cl_event *event, const ClWaitList &waits)
{
    AV_SCOPE("ClIcdRoot::enqueue_fill_image");
    ClObject *const held = busied(queue);
    if (held == nullptr) return CL_INVALID_COMMAND_QUEUE;
    if (wire_of(*held) == nullptr) return CL_OUT_OF_RESOURCES;
    ClObject *const named = judged(image, ClObject::Kind::mem);
    if (named == nullptr) return CL_INVALID_MEM_OBJECT;
    {
        const cl_int moved = bring(*held, named);
        if (moved != CL_SUCCESS) return moved;
    }
    if (named->context() != held->context()) return CL_INVALID_CONTEXT;
    if (colour == nullptr || origin == nullptr || region == nullptr) return CL_INVALID_VALUE;
    if (named->extent().shape() == ClMemExtent::Shape::buffer) return CL_INVALID_MEM_OBJECT;
    {
        const cl_int in_region = named->extent().judge_region(origin, region);
        if (in_region != CL_SUCCESS) return in_region;
    }
    ClientTransport *const wire = wire_of(*held);
    if (wire == nullptr) return CL_OUT_OF_RESOURCES;
    ClHostNumbers listed_room(memory_);
    uint64_t     *listed = nullptr;
    const cl_int judged_list = wait_list(*held, waits.count(), waits.events(), listed_room, listed);
    if (judged_list != CL_SUCCESS) return judged_list;
    uint64_t                 produced = 0u;
    icd::UnansweredTransport unanswered(*wire);
    const cl_int             filled = av::clproto::av_clEnqueueFillImage(
        event != nullptr ? *wire : unanswered, held->wire(), named->wire(), colour, fill_colour_bytes, origin, region,
        waits.count(), waits.count() != 0u ? listed : nullptr, event != nullptr ? &produced : nullptr);
    if (filled == CL_SUCCESS && event != nullptr) hand_over(*wire, *held, produced, event);
    return filled;
}

cl_int ClIcdRoot::enqueue_migrate(cl_command_queue queue, cl_uint count, const cl_mem *objects,
                                  cl_mem_migration_flags flags, cl_event *event, const ClWaitList &waits)
{
    AV_SCOPE("ClIcdRoot::enqueue_migrate");
    ClObject *const held = busied(queue);
    if (held == nullptr) return CL_INVALID_COMMAND_QUEUE;
    if (count == 0u || objects == nullptr) return CL_INVALID_VALUE;
    constexpr cl_mem_migration_flags known_flags =
        CL_MIGRATE_MEM_OBJECT_HOST | CL_MIGRATE_MEM_OBJECT_CONTENT_UNDEFINED;
    if ((flags & ~known_flags) != 0u) return CL_INVALID_VALUE;
    ClHostNumbers   named_room(memory_);
    uint64_t *const named = named_room.room(count);
    if (named == nullptr) return CL_OUT_OF_HOST_MEMORY;
    for (cl_uint index = 0u; index < count; ++index) {
        ClObject *const object = judged(objects[index], ClObject::Kind::mem);
        if (object == nullptr) return CL_INVALID_MEM_OBJECT;
        {
            const cl_int moved = bring(*held, object);
            if (moved != CL_SUCCESS) return moved;
        }
        if (object->context() != held->context()) return CL_INVALID_CONTEXT;
        named[index] = object->wire();
    }
    ClientTransport *const wire = wire_of(*held);
    if (wire == nullptr) return CL_OUT_OF_RESOURCES;
    ClHostNumbers listed_room(memory_);
    uint64_t     *listed = nullptr;
    const cl_int judged_list = wait_list(*held, waits.count(), waits.events(), listed_room, listed);
    if (judged_list != CL_SUCCESS) return judged_list;
    uint64_t                 produced = 0u;
    icd::UnansweredTransport unanswered(*wire);
    const cl_int             moved = av::clproto::av_clEnqueueMigrateMemObjects(
        event != nullptr ? *wire : unanswered, held->wire(), count, named, flags, waits.count(),
        waits.count() != 0u ? listed : nullptr, event != nullptr ? &produced : nullptr);
    if (moved == CL_SUCCESS && event != nullptr) hand_over(*wire, *held, produced, event);
    return moved;
}

cl_mem ClIcdRoot::create_sub_buffer(cl_mem buffer, cl_mem_flags flags, cl_buffer_create_type type, const void *info,
                                    cl_int *error)
{
    AV_SCOPE("ClIcdRoot::create_sub_buffer");
    ClObject *const held = judged(buffer, ClObject::Kind::mem);
    if (held == nullptr || held->sliced_from() != nullptr) {
        report_error(error, CL_INVALID_MEM_OBJECT);
        return nullptr;
    }
    if (type != CL_BUFFER_CREATE_TYPE_REGION || info == nullptr) {
        report_error(error, CL_INVALID_VALUE);
        return nullptr;
    }
    const ClMemFlags asked(flags);
    constexpr cl_mem_flags backing_flags = CL_MEM_USE_HOST_PTR | CL_MEM_ALLOC_HOST_PTR | CL_MEM_COPY_HOST_PTR;
    if (asked.judge() != CL_SUCCESS || (flags & backing_flags) != 0u) {
        report_error(error, CL_INVALID_VALUE);
        return nullptr;
    }
    constexpr cl_mem_flags device_access = CL_MEM_READ_WRITE | CL_MEM_WRITE_ONLY | CL_MEM_READ_ONLY;
    constexpr cl_mem_flags host_access = CL_MEM_HOST_WRITE_ONLY | CL_MEM_HOST_READ_ONLY | CL_MEM_HOST_NO_ACCESS;
    const cl_mem_flags     parent = held->flags();
    cl_mem_flags           inherited = flags;
    if ((flags & device_access) == 0u) inherited |= parent & device_access;
    if ((flags & host_access) == 0u) inherited |= parent & host_access;
    const cl_buffer_region region = *static_cast<const cl_buffer_region *>(info);
    ClientTransport *const wire = wire_of(*held);
    if (wire == nullptr) {
        report_error(error, CL_OUT_OF_RESOURCES);
        return nullptr;
    }
    {
        if (region.size == 0u) {
            report_error(error, CL_INVALID_BUFFER_SIZE);
            return nullptr;
        }
        if (held->extent().shape() == ClMemExtent::Shape::buffer && !held->extent().holds_range(region.origin, region.size)) {
            report_error(error, CL_INVALID_VALUE);
            return nullptr;
        }
        ClDevice *const device = held->context() != nullptr ? devices_.running(*held->context()) : nullptr;
        cl_uint         bits = 0u;
        constexpr cl_uint least_alignment_bytes = 128u;
        if (region.origin % least_alignment_bytes != 0u) {
            report_error(error, CL_MISALIGNED_SUB_BUFFER_OFFSET);
            return nullptr;
        }
        if (region.origin != 0u && device != nullptr &&
            host_device_info(*wire, *device, CL_DEVICE_MEM_BASE_ADDR_ALIGN, sizeof bits, &bits, nullptr) == CL_SUCCESS &&
            bits >= 8u && region.origin % (bits / 8u) != 0u) {
            report_error(error, CL_MISALIGNED_SUB_BUFFER_OFFSET);
            return nullptr;
        }
    }
    cl_int         host_error = CL_SUCCESS;
    const uint64_t made = av::clproto::av_clCreateSubBuffer(*wire, held->wire(), ClMemFlags(inherited).for_host(), type, &region,
                                                                  &host_error);
    if (made == 0u) {
        report_error(error, host_error != CL_SUCCESS ? host_error : CL_OUT_OF_RESOURCES);
        return nullptr;
    }
    ClObject *const context = held->nearest(ClObject::Kind::context);
    void *const     wrapped = wrap(*wire, ClObject::Kind::mem, made, held->context(), context, error);
    if (wrapped == nullptr) return nullptr;
    ClObject *const sub = static_cast<ClObject *>(wrapped);
    sub->keep_flags(inherited);
    sub->extent().as_buffer(region.origin, region.size);
    {
        const ThreadLockHold locked(lock_);
        held->retain();
        sub->slice_of(*held);
    }
    if (held->backed()) sub->back_with(held->backing_offset() + region.origin, region.size);
    if (held->application_memory() != nullptr) sub->use_application_memory(held->application_memory() + region.origin);
    if (held->lent() != nullptr) sub->lend(*held->lent());
    return static_cast<cl_mem>(wrapped);
}

void *ClIcdRoot::map_image(cl_command_queue queue, cl_mem image, cl_bool blocking, cl_map_flags flags,
                           const size_t *origin, const size_t *region, size_t *row_pitch, size_t *slice_pitch,
                           cl_event *event, cl_int *error, const ClWaitList &waits)
{
    AV_SCOPE("ClIcdRoot::map_image");
    static_cast<void>(blocking);
    ClObject *const held = judged(queue, ClObject::Kind::command_queue);
    if (held == nullptr) {
        report_error(error, CL_INVALID_COMMAND_QUEUE);
        return nullptr;
    }
    if (wire_of(*held) == nullptr) {
        report_error(error, CL_OUT_OF_RESOURCES);
        return nullptr;
    }
    ClObject *const named = judged(image, ClObject::Kind::mem);
    if (named == nullptr) {
        report_error(error, CL_INVALID_MEM_OBJECT);
        return nullptr;
    }
    {
        const cl_int moved = bring(*held, named);
        if (moved != CL_SUCCESS) {
            report_error(error, moved);
            return nullptr;
        }
    }
    {
        const cl_int allowed = judge_host_map(*held, *named, flags);
        if (allowed != CL_SUCCESS) {
            report_error(error, allowed);
            return nullptr;
        }
    }
    if (origin == nullptr || region == nullptr || row_pitch == nullptr) {
        report_error(error, CL_INVALID_VALUE);
        return nullptr;
    }
    GuestClContext *const  context = held->context();
    ClientTransport *const wire = context != nullptr ? context->wire() : nullptr;
    if (wire == nullptr) {
        report_error(error, CL_OUT_OF_RESOURCES);
        return nullptr;
    }
    cl_mem_object_type type = 0u;
    if (host_mem_info(*wire, *named, CL_MEM_TYPE, sizeof type, &type, nullptr) != CL_SUCCESS ||
        type == CL_MEM_OBJECT_BUFFER || type == CL_MEM_OBJECT_PIPE) {
        report_error(error, CL_INVALID_MEM_OBJECT);
        return nullptr;
    }
    const bool sliced = type == CL_MEM_OBJECT_IMAGE3D || type == CL_MEM_OBJECT_IMAGE2D_ARRAY ||
                        type == CL_MEM_OBJECT_IMAGE1D_ARRAY;
    if (sliced && slice_pitch == nullptr) {
        report_error(error, CL_INVALID_VALUE);
        return nullptr;
    }
    const ClImageRegion layout(type, origin, region, 0u, 0u, element_bytes(*wire, *named));
    if (!layout.valid()) {
        report_error(error, CL_INVALID_VALUE);
        return nullptr;
    }
    const cl_int settled = settle(*wire, *held, waits);
    if (settled != CL_SUCCESS) {
        report_error(error, settled);
        return nullptr;
    }
    MappedRegion *const taken =
        context->take_image_mapping(named->wire(), type, origin, region, layout.element_bytes(), flags);
    if (taken == nullptr) {
        refusals_.note_map("clEnqueueMapImage: no slot or no staging block for a map", layout.slice_pitch(),
                           context->mappings());
        report_error(error, CL_OUT_OF_HOST_MEMORY);
        return nullptr;
    }
    if ((flags & CL_MAP_WRITE_INVALIDATE_REGION) == 0u) {
        ClTransferChunks chunks(*wire, held->wire(), context->staging());
        const cl_int     read = chunks.read_image(named->wire(), layout, taken->at());
        if (read != CL_SUCCESS) {
            context->give_back_mapping(*taken);
            report_error(error, read);
            return nullptr;
        }
    }
    *row_pitch = layout.row_pitch();
    if (slice_pitch != nullptr)
        *slice_pitch = type == CL_MEM_OBJECT_IMAGE1D_ARRAY ? layout.row_pitch() : sliced ? layout.slice_pitch() : 0u;
    uint8_t *const at = taken->at();
    const cl_int   marked = marker_event(*wire, *held, event, CL_COMMAND_MAP_IMAGE);
    report_error(error, marked);
    return at;
}

cl_int ClIcdRoot::unmap_image(ClientTransport &wire, ClObject &queue, uint64_t image, MappedRegion &region,
                              cl_event *event)
{
    AV_SCOPE("ClIcdRoot::unmap_image");
    GuestClContext *const context = queue.context();
    cl_int                written = CL_SUCCESS;
    if (region.writes_back()) {
        written = drain_unless_idle(wire, queue);
        if (written == CL_SUCCESS) {
            ClTransferChunks chunks(wire, queue.wire(), context->staging());
            written = chunks.write_image(image, region.image_layout(), region.at());
        }
    }
    context->give_back_mapping(region);
    if (written != CL_SUCCESS) return written;
    return marker_event(wire, queue, event, CL_COMMAND_UNMAP_MEM_OBJECT);
}

cl_mem ClIcdRoot::create_image_with_properties(cl_context context, const cl_mem_properties *properties,
                                               cl_mem_flags flags, const cl_image_format *format,
                                               const cl_image_desc *desc, void *host_pointer, cl_int *error)
{
    AV_SCOPE("ClIcdRoot::create_image_with_properties");
    ClPropertyList list;
    const cl_int   judged_list = judge(properties, nullptr, 0u, list);
    if (judged_list != CL_SUCCESS) {
        report_error(error, judged_list);
        return nullptr;
    }
    return create_image(context, flags, format, desc, host_pointer, error);
}

cl_mem ClIcdRoot::create_pipe(cl_context context, cl_mem_flags flags, cl_uint packet_bytes, cl_uint packets,
                              const cl_pipe_properties *properties, cl_int *error)
{
    AV_SCOPE("ClIcdRoot::create_pipe");
    ClObject *const held = judged(context, ClObject::Kind::context);
    if (held == nullptr) {
        report_error(error, CL_INVALID_CONTEXT);
        return nullptr;
    }
    if (properties != nullptr && properties[0] != 0) {
        report_error(error, CL_INVALID_VALUE);
        return nullptr;
    }
    ClientTransport *const wire = wire_of(*held);
    if (wire == nullptr) {
        report_error(error, CL_OUT_OF_RESOURCES);
        return nullptr;
    }
    cl_int         host_error = CL_SUCCESS;
    const uint64_t made = av::clproto::av_clCreatePipe(*wire, held->wire(), flags, packet_bytes, packets, nullptr,
                                                       &host_error);
    if (made == 0u) {
        report_error(error, host_error != CL_SUCCESS ? host_error : CL_OUT_OF_RESOURCES);
        return nullptr;
    }
    return static_cast<cl_mem>(wrap(*wire, ClObject::Kind::mem, made, held->context(), held, error));
}

cl_int ClIcdRoot::pipe_info(cl_mem pipe, cl_pipe_info name, size_t value_bytes, void *value, size_t *size_ret)
{
    AV_SCOPE("ClIcdRoot::pipe_info");
    ClObject *const held = judged(pipe, ClObject::Kind::mem);
    if (held == nullptr) return CL_INVALID_MEM_OBJECT;
    ClientTransport *const wire = wire_of(*held);
    if (wire == nullptr) return CL_OUT_OF_RESOURCES;
    return av::clproto::av_clGetPipeInfo(*wire, held->wire(), name, value_bytes, value, size_ret);
}

cl_int ClIcdRoot::svm_from_guest(ClientTransport &wire, ClObject &queue, uint64_t to, const void *from, size_t bytes)
{
    AV_SCOPE("ClIcdRoot::svm_from_guest");
    GuestClContext *const context = queue.context();
    ClObject *const       owner = queue.nearest(ClObject::Kind::context);
    cl_int                made = CL_SUCCESS;
    const uint64_t        through =
        av::clproto::av_clCreateBuffer(wire, host_context_of(*context, *owner), CL_MEM_READ_WRITE, bytes, nullptr, &made);
    if (through == 0u) return made != CL_SUCCESS ? made : CL_OUT_OF_RESOURCES;
    ClTransferChunks chunks(wire, queue.wire(), context->staging());
    cl_int           moved = chunks.write(through, 0u, bytes, from);
    if (moved == CL_SUCCESS) {
        cl_int         map_error = CL_SUCCESS;
        const uint64_t mapped = av::clproto::av_clEnqueueMapBuffer(wire, queue.wire(), through, CL_TRUE, CL_MAP_READ,
                                                                   0u, bytes, 0u, nullptr, nullptr, &map_error);
        moved = mapped != 0u ? CL_SUCCESS : (map_error != CL_SUCCESS ? map_error : CL_MAP_FAILURE);
        if (mapped != 0u) {
            moved = av::clproto::av_clEnqueueSVMMemcpy(wire, queue.wire(), CL_FALSE, to, mapped, bytes, 0u, nullptr,
                                                       nullptr);
            const cl_int unmapped = av::clproto::av_clEnqueueUnmapMemObject(wire, queue.wire(), through, mapped, 0u,
                                                                            nullptr, nullptr);
            if (moved == CL_SUCCESS) moved = unmapped;
        }
    }
    give_back_to_host(wire, ClObject::Kind::mem, through);
    queue.busy();
    return moved;
}

cl_int ClIcdRoot::svm_to_guest(ClientTransport &wire, ClObject &queue, void *to, uint64_t from, size_t bytes)
{
    AV_SCOPE("ClIcdRoot::svm_to_guest");
    GuestClContext *const context = queue.context();
    ClObject *const       owner = queue.nearest(ClObject::Kind::context);
    cl_int                made = CL_SUCCESS;
    const uint64_t        through =
        av::clproto::av_clCreateBuffer(wire, host_context_of(*context, *owner), CL_MEM_READ_WRITE, bytes, nullptr, &made);
    if (through == 0u) return made != CL_SUCCESS ? made : CL_OUT_OF_RESOURCES;
    cl_int         map_error = CL_SUCCESS;
    const uint64_t mapped = av::clproto::av_clEnqueueMapBuffer(wire, queue.wire(), through, CL_TRUE,
                                                               CL_MAP_WRITE_INVALIDATE_REGION, 0u, bytes, 0u, nullptr,
                                                               nullptr, &map_error);
    cl_int moved = mapped != 0u ? CL_SUCCESS : (map_error != CL_SUCCESS ? map_error : CL_MAP_FAILURE);
    if (mapped != 0u) {
        moved = av::clproto::av_clEnqueueSVMMemcpy(wire, queue.wire(), CL_FALSE, mapped, from, bytes, 0u, nullptr,
                                                   nullptr);
        const cl_int unmapped =
            av::clproto::av_clEnqueueUnmapMemObject(wire, queue.wire(), through, mapped, 0u, nullptr, nullptr);
        if (moved == CL_SUCCESS) moved = unmapped;
    }
    queue.busy();
    if (moved == CL_SUCCESS) moved = drain_unless_idle(wire, queue);
    if (moved == CL_SUCCESS) {
        ClTransferChunks chunks(wire, queue.wire(), context->staging());
        moved = chunks.read(through, 0u, bytes, to);
    }
    give_back_to_host(wire, ClObject::Kind::mem, through);
    return moved;
}

cl_int ClIcdRoot::svm_memcpy(cl_command_queue queue, cl_bool blocking, void *to, const void *from, size_t bytes,
                             cl_event *event, const ClWaitList &waits)
{
    AV_SCOPE("ClIcdRoot::svm_memcpy");
    ClObject *const held = judged(queue, ClObject::Kind::command_queue);
    if (held == nullptr) return CL_INVALID_COMMAND_QUEUE;
    if (to == nullptr || from == nullptr) return CL_INVALID_VALUE;
    if (bytes == 0u) return enqueue_marker(queue, waits.count(), waits.events(), event);
    const uintptr_t target = reinterpret_cast<uintptr_t>(to);
    const uintptr_t source = reinterpret_cast<uintptr_t>(from);
    if ((target <= source && source - target < bytes) || (source < target && target - source < bytes))
        return CL_MEM_COPY_OVERLAP;
    GuestClContext *const  context = held->context();
    ClientTransport *const wire = context != nullptr ? context->wire() : nullptr;
    if (wire == nullptr) return CL_OUT_OF_RESOURCES;
    ClHostNumbers listed_room(memory_);
    uint64_t     *listed = nullptr;
    const cl_int judged_list = wait_list(*held, waits.count(), waits.events(), listed_room, listed);
    if (judged_list != CL_SUCCESS) return judged_list;
    uint64_t              into_host = 0u;
    uint64_t              from_host = 0u;
    const SvmTable::Reach into = context->svm().reach(to, bytes, into_host);
    const SvmTable::Reach out_of = context->svm().reach(from, bytes, from_host);
    if (into == SvmTable::Reach::beyond || out_of == SvmTable::Reach::beyond) return CL_INVALID_VALUE;
    const bool into_shared = into == SvmTable::Reach::inside;
    const bool from_shared = out_of == SvmTable::Reach::inside;
    if (into_shared) context->svm().note_device_write(to);
    if (into_shared && from_shared) {
        held->busy();
        uint64_t     produced = 0u;
        const bool   wanted = event != nullptr || blocking == CL_TRUE;
        const cl_int copied = av::clproto::av_clEnqueueSVMMemcpy(
            *wire, held->wire(), CL_FALSE, into_host, from_host,
            bytes, waits.count(), waits.count() != 0u ? listed : nullptr, wanted ? &produced : nullptr);
        if (copied != CL_SUCCESS || !wanted) return copied;
        cl_int waited = CL_SUCCESS;
        if (blocking == CL_TRUE) {
            static_cast<void>(av::clproto::av_clFlush(*wire, held->wire()));
            waited = waits_.until_complete(*wire, &produced, 1u, icd::SlicedWait::forever, context->wakes());
        }
        hand_over(*wire, *held, produced, event);
        return waited;
    }
    const cl_int settled = settle(*wire, *held, waits);
    if (settled != CL_SUCCESS) return settled;
    cl_int moved = CL_SUCCESS;
    if (into_shared) {
        moved = svm_from_guest(*wire, *held, into_host, from, bytes);
    } else if (from_shared) {
        moved = svm_to_guest(*wire, *held, to, from_host, bytes);
    } else {
        __builtin_memcpy(to, from, bytes);
    }
    if (moved != CL_SUCCESS) return moved;
    return marker_event(*wire, *held, event, CL_COMMAND_SVM_MEMCPY);
}

cl_int ClIcdRoot::svm_mem_fill(cl_command_queue queue, void *pointer, const void *pattern, size_t pattern_bytes,
                               size_t bytes, cl_event *event, const ClWaitList &waits)
{
    AV_SCOPE("ClIcdRoot::svm_mem_fill");
    ClObject *const held = busied(queue);
    if (held == nullptr) return CL_INVALID_COMMAND_QUEUE;
    GuestClContext *const context = held->context();
    if (context == nullptr) return CL_INVALID_CONTEXT;
    const bool valid_pattern = pattern_bytes != 0u && (pattern_bytes & (pattern_bytes - 1u)) == 0u && pattern_bytes <= 128u;
    if (pattern == nullptr || !valid_pattern || bytes == 0u || bytes % pattern_bytes != 0u ||
        reinterpret_cast<uintptr_t>(pointer) % pattern_bytes != 0u)
        return CL_INVALID_VALUE;
    uint64_t host = 0u;
    if (context->svm().reach(pointer, bytes, host) != SvmTable::Reach::inside) return CL_INVALID_VALUE;
    ClientTransport *const wire = context->wire();
    if (wire == nullptr) return CL_OUT_OF_RESOURCES;
    ClHostNumbers listed_room(memory_);
    uint64_t     *listed = nullptr;
    const cl_int judged_list = wait_list(*held, waits.count(), waits.events(), listed_room, listed);
    if (judged_list != CL_SUCCESS) return judged_list;
    context->svm().note_device_write(pointer);
    uint64_t                 produced = 0u;
    icd::UnansweredTransport unanswered(*wire);
    const cl_int             done = av::clproto::av_clEnqueueSVMMemFill(
        event != nullptr ? *wire : unanswered, held->wire(), host, pattern,
        pattern_bytes, bytes, waits.count(), waits.count() != 0u ? listed : nullptr,
        event != nullptr ? &produced : nullptr);
    if (done == CL_SUCCESS && event != nullptr) hand_over(*wire, *held, produced, event);
    return done;
}

cl_int ClIcdRoot::enqueue_svm_free(cl_command_queue queue, cl_uint count, void *pointers[], SvmFreed freed,
                                   void *user_data, cl_event *event, const ClWaitList &waits)
{
    AV_SCOPE("ClIcdRoot::enqueue_svm_free");
    ClObject *const held = judged(queue, ClObject::Kind::command_queue);
    if (held == nullptr) return CL_INVALID_COMMAND_QUEUE;
    GuestClContext *const context = held->context();
    ClObject *const       owner = held->nearest(ClObject::Kind::context);
    if (context == nullptr || owner == nullptr) return CL_INVALID_CONTEXT;
    if (count == 0u || pointers == nullptr) return CL_INVALID_VALUE;
    for (cl_uint index = 0u; index < count; ++index) {
        if (pointers[index] == nullptr) return CL_INVALID_VALUE;
    }
    ClientTransport *const wire = context->wire();
    if (wire == nullptr) return CL_OUT_OF_RESOURCES;
    ClHostNumbers listed_room(memory_);
    uint64_t     *listed = nullptr;
    const cl_int judged_list = wait_list(*held, waits.count(), waits.events(), listed_room, listed);
    if (judged_list != CL_SUCCESS) return judged_list;
    ClSvmFree *command = nullptr;
    {
        const ThreadLockHold locked(lock_);
        if (svm_frees_.create(command, memory_, svm_frees_, lock_, *this) != Status::ok) return CL_OUT_OF_HOST_MEMORY;
    }
    if (command->take(queue, reinterpret_cast<cl_context>(owner), pointers, count, freed, user_data) != Status::ok) {
        command->complete(CL_OUT_OF_HOST_MEMORY);
        return CL_OUT_OF_HOST_MEMORY;
    }
    return gate_svm_free(*wire, *held, host_context_of(*context, *owner), *command, waits.count(), listed, event);
}

// The free runs on the event watcher once a marker carrying the command's wait list completes, so the application's
// thread never waits for the queue. A second marker, held back by a host user event the free ends, stands for the
// command: the event the application holds and every later command of an in-order queue follow the free as they
// would follow a driver's own clEnqueueSVMFree.
cl_int ClIcdRoot::gate_svm_free(ClientTransport &wire, ClObject &queue, uint64_t host_context, ClSvmFree &command,
                                uint32_t count, const uint64_t *listed, cl_event *event)
{
    AV_SCOPE("ClIcdRoot::gate_svm_free");
    cl_int         answer = CL_SUCCESS;
    const uint64_t done = av::clproto::av_clCreateUserEvent(wire, host_context, &answer);
    if (done == 0u) {
        if (answer == CL_SUCCESS) answer = CL_OUT_OF_RESOURCES;
        command.complete(answer);
        return answer;
    }
    command.gate(wire, done);
    uint64_t marker = 0u;
    answer = av::clproto::av_clEnqueueMarkerWithWaitList(wire, queue.wire(), count, count != 0u ? listed : nullptr, &marker);
    if (answer != CL_SUCCESS) {
        command.complete(answer);
        return answer;
    }
    queue.busy();
    void *const watched = wrap(wire, ClObject::Kind::event, marker, queue.context(), &queue, &answer);
    if (watched == nullptr) {
        command.complete(answer);
        return answer;
    }
    uint64_t after = 0u;
    answer = av::clproto::av_clEnqueueMarkerWithWaitList(wire, queue.wire(), 1u, &done, event != nullptr ? &after : nullptr);
    if (answer == CL_SUCCESS) answer = watch_event(static_cast<cl_event>(watched), CL_COMPLETE, &svm_free_due, &command);
    static_cast<void>(release(watched, ClObject::Kind::event));
    if (answer != CL_SUCCESS) {
        if (after != 0u) give_back_to_host(wire, ClObject::Kind::event, after);
        command.complete(answer);
        return answer;
    }
    if (event == nullptr) return CL_SUCCESS;
    hand_over(wire, queue, after, event);
    if (*event != nullptr) static_cast<ClObject *>(static_cast<void *>(*event))->keep_command_type(CL_COMMAND_SVM_FREE);
    return CL_SUCCESS;
}

cl_int ClIcdRoot::enqueue_svm_migrate(cl_command_queue queue, cl_uint count, const void **pointers,
                                      cl_event *event, const ClWaitList &waits)
{
    AV_SCOPE("ClIcdRoot::enqueue_svm_migrate");
    ClObject *const held = judged(queue, ClObject::Kind::command_queue);
    if (held == nullptr) return CL_INVALID_COMMAND_QUEUE;
    GuestClContext *const context = held->context();
    if (context == nullptr) return CL_INVALID_CONTEXT;
    if (count == 0u || pointers == nullptr) return CL_INVALID_VALUE;
    for (cl_uint index = 0u; index < count; ++index) {
        if (context->svm().host_address_of(pointers[index]) == 0u) return CL_INVALID_VALUE;
    }
    return enqueue_marker(queue, waits.count(), waits.events(), event);
}

}
