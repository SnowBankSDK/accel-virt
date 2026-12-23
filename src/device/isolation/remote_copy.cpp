#include "device/isolation/remote_copy.hpp"

#include "core/support/text_buffer.hpp"
#include "core/trace/function_scope.hpp"
#include "device/host/host.hpp"
#include "proto/resources/surface_pair.hpp"

namespace av {

RemoteCopy::RemoteCopy(Host &host)
    : host_(host), lock_(nullptr), concluded_(nullptr), send_call_(host), request_(), phase_(Phase::idle),
      admitting_(false), copied_(false), sequence_(0u), told_(false), abandoned_(false)
{
    AV_SCOPE("RemoteCopy::RemoteCopy");
}

RemoteCopy::~RemoteCopy()
{
    AV_SCOPE("RemoteCopy::~RemoteCopy");
    release();
}

Status RemoteCopy::initialize(HostRoutine send, void *context)
{
    AV_SCOPE("RemoteCopy::initialize");
    host_.require_main_loop("RemoteCopy::initialize");
    if (lock_ != nullptr) return Status::ok;
    Status status = host_.create_mutex(lock_);
    if (status == Status::ok) status = host_.create_event(concluded_);
    if (status == Status::ok) status = send_call_.open(send, context);
    if (status != Status::ok) release();
    return status;
}

void RemoteCopy::release()
{
    AV_SCOPE("RemoteCopy::release");
    if (lock_ == nullptr) return;
    host_.lock_mutex(lock_);
    admitting_ = false;
    conclude(false);
    send_call_.close();
    host_.unlock_mutex(lock_);
    if (abandoned_) return;
    if (concluded_ != nullptr) host_.destroy_event(concluded_);
    host_.destroy_mutex(lock_);
    concluded_ = nullptr;
    lock_ = nullptr;
}

void RemoteCopy::admit()
{
    AV_SCOPE("RemoteCopy::admit");
    if (lock_ == nullptr) return;
    host_.lock_mutex(lock_);
    admitting_ = true;
    host_.unlock_mutex(lock_);
}

void RemoteCopy::refuse()
{
    AV_SCOPE("RemoteCopy::refuse");
    if (lock_ == nullptr) return;
    host_.lock_mutex(lock_);
    admitting_ = false;
    conclude(false);
    host_.unlock_mutex(lock_);
}

void RemoteCopy::abandon()
{
    AV_SCOPE("RemoteCopy::abandon");
    refuse();
    // A present thread that did not stop in time may still wait here or ask for a copy: its lock and its event outlive
    // this object.
    abandoned_ = true;
}

bool RemoteCopy::copy(const SurfacePair &surfaces, const AvCopyRegion *regions, uint32_t count, uint32_t wait_ms)
{
    AV_SCOPE("RemoteCopy::copy");
    if (lock_ == nullptr || !surfaces.names() || regions == nullptr || count == 0u) return false;
    constexpr uint64_t nanoseconds_per_millisecond = 1000000u;
    const uint64_t     deadline = host_.monotonic_nanoseconds() + uint64_t{wait_ms} * nanoseconds_per_millisecond;
    CopySurfaceMessage request(surfaces);
    for (uint32_t index = 0u; index < count; index++) {
        const AvCopyRegion &region = regions[index];
        if (request.append(PresentRegion(region.source_x, region.source_y, region.destination_x, region.destination_y,
                                         region.width, region.height)) != Status::ok)
            return false;
    }
    return post(request) && await(deadline);
}

bool RemoteCopy::post(const CopySurfaceMessage &request)
{
    AV_SCOPE("RemoteCopy::post");
    host_.lock_mutex(lock_);
    const bool admitted = admitting_ && phase_ == Phase::idle;
    if (admitted) {
        request_ = request;
        phase_ = Phase::posted;
        send_call_.schedule();
    }
    host_.unlock_mutex(lock_);
    return admitted;
}

bool RemoteCopy::await(uint64_t deadline)
{
    AV_SCOPE("RemoteCopy::await");
    for (;;) {
        const bool in_time = host_.wait_event_until(concluded_, deadline);
        host_.lock_mutex(lock_);
        // The signal of a copy concluded as its wait ran out is still up when the next one waits.
        if (phase_ == Phase::concluded || !in_time) break;
        host_.unlock_mutex(lock_);
    }
    const Phase    phase = phase_;
    const uint64_t sequence = sequence_;
    const bool     copied = phase == Phase::concluded && copied_;
    phase_ = Phase::idle;
    sequence_ = 0u;
    host_.unlock_mutex(lock_);
    if (phase != Phase::concluded) tell_unanswered(phase, sequence);
    return copied;
}

void RemoteCopy::tell_unanswered(Phase phase, uint64_t sequence)
{
    AV_SCOPE("RemoteCopy::tell_unanswered");
    if (told_) return;
    told_ = true;
    char       bytes[128];
    TextBuffer message(bytes, sizeof bytes);
    message.append("virtio-gpu-av: a surface copy failed at its time limit: ");
    if (phase == Phase::posted) {
        message.append("the main loop had not sent it");
    } else {
        message.append("the renderer had not answered request ");
        message.append_decimal(sequence);
    }
    host_.log(message.text());
}

bool RemoteCopy::take(uint8_t *body, size_t capacity, uint32_t &length)
{
    AV_SCOPE("RemoteCopy::take");
    host_.require_main_loop("RemoteCopy::take");
    host_.lock_mutex(lock_);
    const bool taken = phase_ == Phase::posted && request_.encode(body, capacity) == Status::ok;
    if (taken) {
        length = static_cast<uint32_t>(request_.encoded_length());
        phase_ = Phase::taken;
    }
    host_.unlock_mutex(lock_);
    return taken;
}

void RemoteCopy::sent(uint64_t sequence)
{
    AV_SCOPE("RemoteCopy::sent");
    host_.lock_mutex(lock_);
    if (phase_ == Phase::taken) sequence_ = sequence;
    host_.unlock_mutex(lock_);
}

bool RemoteCopy::answer(uint64_t sequence, bool copied)
{
    AV_SCOPE("RemoteCopy::answer");
    if (lock_ == nullptr) return false;
    host_.lock_mutex(lock_);
    const bool awaited = phase_ == Phase::taken && sequence_ == sequence;
    if (awaited) conclude(copied);
    host_.unlock_mutex(lock_);
    return awaited;
}

void RemoteCopy::fail()
{
    AV_SCOPE("RemoteCopy::fail");
    if (lock_ == nullptr) return;
    host_.lock_mutex(lock_);
    conclude(false);
    host_.unlock_mutex(lock_);
}

void RemoteCopy::conclude(bool copied)
{
    AV_SCOPE("RemoteCopy::conclude");
    if (phase_ != Phase::posted && phase_ != Phase::taken) return;
    phase_ = Phase::concluded;
    sequence_ = 0u;
    copied_ = copied;
    host_.signal_event(concluded_);
}

bool RemoteCopy::invariants_hold() const
{
    AV_SCOPE("RemoteCopy::invariants_hold");
    if (lock_ == nullptr) return concluded_ == nullptr && !send_call_.opened() && phase_ == Phase::idle;
    host_.lock_mutex(lock_);
    const bool waiting = phase_ == Phase::posted || phase_ == Phase::taken;
    const bool held = (admitting_ || !waiting) && (phase_ == Phase::taken || sequence_ == 0u);
    host_.unlock_mutex(lock_);
    return held;
}

}
