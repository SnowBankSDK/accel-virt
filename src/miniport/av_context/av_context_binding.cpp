#include "miniport/av_context/av_context_binding.hpp"

#include "miniport/av_context/ring_submitter.hpp"

#include "core/trace/function_scope.hpp"
#include "miniport/virtio/virtio_gpu_device.hpp"
#include "proto/context/capset_info.hpp"
#include "proto/context/context_setup.hpp"
#include "proto/submission/submission_descriptor.hpp"
#include "proto/virtio_gpu/gpu_response.hpp"
#include "proto/virtio_gpu/gpu_response_reader.hpp"
#include "proto/virtio_gpu/av_request_writer.hpp"

namespace av {

AvContextBinding::AvContextBinding(Platform &platform, RegisterWindow &doorbells,
                                     const AvContextRecord &record, uint32_t slot, uint32_t generation,
                                     uint8_t *request, size_t capacity)
    : context_(platform, doorbells), record_(record),
      context_id_(slot + RingSubmitter::doorbell_pages * (generation % generations) + 1u), doorbell_(slot),
      first_resource_id_(first_resource_id +
                         resources_per_context * (slot + RingSubmitter::doorbell_pages * (generation % generations))),
      request_(request), capacity_(capacity),
      answer_{}
      {
          AV_SCOPE("AvContextBinding::AvContextBinding");
      }

Status AvContextBinding::set_up(VirtioGpuDevice &device, const CapsetInfo &capset, const ContextPages &pages)
{
    AV_SCOPE("AvContextBinding::set_up");
    const ProtocolVersion ours(ProtocolVersion::current_major, ProtocolVersion::current_minor);
    const ContextSetup    setup(capset.version().negotiated_with(ours), record_.sub_api(), first_resource_id_,
                                record_.ring_order(), first_resource_id_ + 1u, doorbell_, first_resource_id_ + 2u,
                                record_.options());
    if (!setup.options_fit()) return Status::invalid_parameter;
    const Status begun = context_.set_up(capset, context_id_, setup, pages);
    if (begun != Status::ok) return begun;
    run_sequence(device);
    return context_.state() == GuestContext::State::established ? Status::ok : Status::not_supported;
}

Status AvContextBinding::tear_down(VirtioGpuDevice &device)
{
    AV_SCOPE("AvContextBinding::tear_down");
    const Status begun = context_.tear_down();
    if (begun != Status::ok) return begun;
    run_sequence(device);
    return context_.release();
}

Status AvContextBinding::finish_tear_down(VirtioGpuDevice &device)
{
    AV_SCOPE("AvContextBinding::finish_tear_down");
    if (context_.state() != GuestContext::State::tearing_down) return context_.release();
    run_sequence(device);
    return context_.release();
}

void AvContextBinding::abandon()
{
    AV_SCOPE("AvContextBinding::abandon");
    context_.abandon();
    static_cast<void>(context_.release());
}

Status AvContextBinding::submit(const SubmissionDescriptor &submission)
{
    AV_SCOPE("AvContextBinding::submit");
    return context_.submit(submission);
}

void AvContextBinding::kick_if_behind()
{
    AV_SCOPE("AvContextBinding::kick_if_behind");
    context_.kick_if_behind();
}

void AvContextBinding::fail(FaultCode reason)
{
    AV_SCOPE("AvContextBinding::fail");
    context_.fail(reason);
}

uint64_t AvContextBinding::next_begin() const
{
    AV_SCOPE("AvContextBinding::next_begin");
    return context_.next_begin();
}

void AvContextBinding::kick()
{
    AV_SCOPE("AvContextBinding::kick");
    context_.kick();
}

void AvContextBinding::user_mode_submits(uint64_t *progress)
{
    AV_SCOPE("AvContextBinding::user_mode_submits");
    context_.user_mode_submits(progress);
}

void AvContextBinding::driver_submits()
{
    AV_SCOPE("AvContextBinding::driver_submits");
    context_.driver_submits();
}

bool AvContextBinding::forget_progress(const uint64_t *progress)
{
    AV_SCOPE("AvContextBinding::forget_progress");
    return context_.forget_progress(progress);
}

Status AvContextBinding::serve()
{
    AV_SCOPE("AvContextBinding::serve");
    return context_.serve();
}

void AvContextBinding::run_sequence(VirtioGpuDevice &device)
{
    AV_SCOPE("AvContextBinding::run_sequence");
    for (;;) {
        size_t       length = 0u;
        const Status next = context_.next_request(request_, capacity_, length);
        if (next != Status::ok) break;
        uint32_t     written = 0u;
        const Status asked = device.ask_control(request_, length, answer_, sizeof answer_, written);
        if (asked != Status::ok) {
            context_.unanswered(asked == Status::not_found);
            break;
        }
        if (context_.accept(answer_, written) != Status::ok) break;
    }
}

GuestContext::State AvContextBinding::state() const
{
    AV_SCOPE("AvContextBinding::state");
    return context_.state();
}
bool                AvContextBinding::established() const
{
    AV_SCOPE("AvContextBinding::established");
    return context_.state() == GuestContext::State::established;
}
uint32_t            AvContextBinding::context_id() const
{
    AV_SCOPE("AvContextBinding::context_id");
    return context_id_;
}
SubApi              AvContextBinding::sub_api() const
{
    AV_SCOPE("AvContextBinding::sub_api");
    return record_.sub_api();
}
uint64_t            AvContextBinding::completed() const
{
    AV_SCOPE("AvContextBinding::completed");
    return context_.completed();
}
uint64_t            AvContextBinding::packets() const
{
    AV_SCOPE("AvContextBinding::packets");
    return context_.packets();
}
uint64_t            AvContextBinding::raised() const
{
    AV_SCOPE("AvContextBinding::raised");
    return context_.raised();
}
bool                AvContextBinding::faulted() const
{
    AV_SCOPE("AvContextBinding::faulted");
    return context_.faulted();
}

bool AvContextBinding::invariants_hold() const
{
    AV_SCOPE("AvContextBinding::invariants_hold");
    return context_.invariants_hold();
}

}
