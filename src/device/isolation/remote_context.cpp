#include "device/isolation/remote_context.hpp"

#include "core/support/scope_exit.hpp"
#include "core/trace/function_scope.hpp"
#include "device/fence/fence_interrupts.hpp"
#include "device/fence/fence_window.hpp"
#include "device/host/host.hpp"
#include "device/isolation/renderer_link.hpp"
#include "proto/context/context_setup.hpp"
#include "proto/renderer/bind_context_message.hpp"
#include "proto/submission/fault_code.hpp"
#include "proto/submission/fence_page.hpp"

namespace av {

RemoteContext::RemoteContext(Host &host, BlobTable &blobs, FenceInterrupts &interrupts, uint32_t id, const char *name)
    : host_(host), interrupts_(interrupts), binding_(host, blobs), id_(id), label_(name), doorbell_event_(nullptr), lost_(false),
      retiring_(false), sequence_(0u), deadline_(0u), bind_reply_(), asking_(false), bind_sequence_(0u),
      bind_deadline_(0u)
{
    AV_SCOPE("RemoteContext::RemoteContext");
}

RemoteContext::~RemoteContext()
{
    AV_SCOPE("RemoteContext::~RemoteContext");
    unbind();
}

Status RemoteContext::connect_doorbell(uint32_t index, int &descriptor)
{
    AV_SCOPE("RemoteContext::connect_doorbell");
    descriptor = -1;
    const Status made = host_.create_event(doorbell_event_);
    if (made != Status::ok) return made;
    descriptor = host_.event_descriptor(doorbell_event_);
    if (descriptor < 0) {
        host_.destroy_event(doorbell_event_);
        doorbell_event_ = nullptr;
        return Status::not_supported;
    }
    host_.connect_doorbell(doorbell_event_, index);
    return Status::ok;
}

void RemoteContext::disconnect_doorbell()
{
    AV_SCOPE("RemoteContext::disconnect_doorbell");
    if (doorbell_event_ == nullptr) return;
    host_.disconnect_doorbell(doorbell_event_, binding_.doorbell());
    host_.destroy_event(doorbell_event_);
    doorbell_event_ = nullptr;
}

Status RemoteContext::bind(const ContextSetup &setup, const CapsetInfo &capset, RendererLink &link,
                           ContextReply &reply, uint64_t deadline, Status &outcome)
{
    AV_SCOPE("RemoteContext::bind");
    host_.require_main_loop("RemoteContext::bind");
    outcome = Status::invalid_state;
    if (binding_.bound() || lost_) return Status::ok;
    uint8_t setup_bytes[ContextSetup::encoded_size] = {};
    outcome = Status::invalid_parameter;
    if (setup.encode(setup_bytes, sizeof setup_bytes) != Status::ok) return Status::ok;
    outcome = binding_.bind(setup, capset);
    if (outcome != Status::ok) return Status::ok;
    ScopeExit unbind([this] { binding_.unbind(); });
    int descriptor = -1;
    outcome = connect_doorbell(setup.doorbell(), descriptor);
    if (outcome != Status::ok) return Status::ok;
    ScopeExit disconnect([this] { disconnect_doorbell(); });
    const BindContextMessage message(id_, setup_bytes, static_cast<uint32_t>(ContextSetup::encoded_size), setup.doorbell());
    uint8_t                  body[BindContextMessage::fixed_size + ContextSetup::encoded_size] = {};
    outcome = Status::invalid_parameter;
    if (message.encode(body, sizeof body) != Status::ok) return Status::ok;
    outcome = reply.hold();
    if (outcome != Status::ok) return Status::ok;
    // From here the held reply is answered by the renderer's reply or, if the send fails, by the loss that follows.
    disconnect.dismiss();
    unbind.dismiss();
    bind_reply_ = reply;
    asking_ = true;
    bind_deadline_ = deadline;
    return link.ask(RendererMessageHeader::Kind::bind_context, body, static_cast<uint32_t>(message.encoded_length()),
                    &descriptor, 1u, bind_sequence_);
}

void RemoteContext::answer_bind(Status outcome)
{
    AV_SCOPE("RemoteContext::answer_bind");
    host_.require_main_loop("RemoteContext::answer_bind");
    if (!asking_) return;
    asking_ = false;
    if (outcome != Status::ok) {
        disconnect_doorbell();
        binding_.unbind();
    }
    bind_reply_.conclude(outcome);
}

bool RemoteContext::awaits_bind(uint64_t sequence) const
{
    AV_SCOPE("RemoteContext::awaits_bind");
    return asking_ && bind_sequence_ == sequence;
}

bool RemoteContext::asking() const
{
    AV_SCOPE("RemoteContext::asking");
    return asking_;
}

void RemoteContext::unbind()
{
    AV_SCOPE("RemoteContext::unbind");
    disconnect_doorbell();
    binding_.unbind();
}

void RemoteContext::lose()
{
    AV_SCOPE("RemoteContext::lose");
    host_.require_main_loop("RemoteContext::lose");
    if (lost_) return;
    // A context the dead renderer made is unknown to the next one, bound or not.
    lost_ = true;
    // A bind still out was never confirmed to the guest, so it is refused as a failed bind was, with no fence to fault.
    answer_bind(Status::invalid_state);
    if (!binding_.bound()) return;
    disconnect_doorbell();
    const FenceWindow window = binding_.fence_window();
    FencePage         last;
    if (window.read(last) != Status::ok) last = FencePage(0u, 0u);
    static_cast<void>(window.publish(FencePage(last.completed_fence(), last.progress() + 1u,
                                               static_cast<uint32_t>(FaultCode::device_lost))));
    interrupts_.raise(binding_.doorbell());
}

void RemoteContext::retire(uint64_t sequence, uint64_t deadline)
{
    AV_SCOPE("RemoteContext::retire");
    host_.require_main_loop("RemoteContext::retire");
    if (asking_) {
        asking_ = false;
        bind_reply_.conclude(Status::invalid_state);
    }
    disconnect_doorbell();
    retiring_ = true;
    sequence_ = sequence;
    deadline_ = deadline;
}

bool RemoteContext::retiring() const
{
    AV_SCOPE("RemoteContext::retiring");
    return retiring_;
}

bool RemoteContext::awaits(uint64_t sequence) const
{
    AV_SCOPE("RemoteContext::awaits");
    return retiring_ && sequence_ == sequence;
}

void RemoteContext::earlier(uint64_t &deadline) const
{
    AV_SCOPE("RemoteContext::earlier");
    if (retiring_ && deadline_ < deadline) deadline = deadline_;
    if (asking_ && bind_deadline_ < deadline) deadline = bind_deadline_;
}

bool RemoteContext::pins(uint32_t resource) const
{
    AV_SCOPE("RemoteContext::pins");
    return binding_.pins(resource);
}

uint32_t RemoteContext::id() const
{
    AV_SCOPE("RemoteContext::id");
    return id_;
}

const char *RemoteContext::label() const
{
    AV_SCOPE("RemoteContext::label");
    return label_.text();
}

bool RemoteContext::bound() const
{
    AV_SCOPE("RemoteContext::bound");
    return binding_.bound();
}

bool RemoteContext::lost() const
{
    AV_SCOPE("RemoteContext::lost");
    return lost_;
}

SubApi RemoteContext::sub_api() const
{
    AV_SCOPE("RemoteContext::sub_api");
    return binding_.sub_api();
}

uint32_t RemoteContext::doorbell() const
{
    AV_SCOPE("RemoteContext::doorbell");
    return binding_.doorbell();
}

bool RemoteContext::invariants_hold() const
{
    AV_SCOPE("RemoteContext::invariants_hold");
    if (asking_ && doorbell_event_ == nullptr) return false;
    return doorbell_event_ == nullptr || (binding_.bound() && !lost_ && !retiring_);
}

}
