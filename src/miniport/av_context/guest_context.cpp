#include "miniport/av_context/guest_context.hpp"

#include "core/platform/spin_lock_guard.hpp"
#include "core/trace/function_scope.hpp"
#include "proto/context/capset_info.hpp"
#include "proto/context/context_setup.hpp"
#include "proto/submission/ring_header.hpp"

namespace av {

GuestContext::GuestContext(Platform &platform, RegisterWindow &doorbells)
    : platform_(platform), lock_(platform, LockRank::av_context), pages_(), sequence_(platform), fences_(),
      submitter_(platform, doorbells, fences_), observer_(platform, fences_), progress_(nullptr), order_(0u),
      doorbell_(0u),
      state_(State::idle)
      {
          AV_SCOPE("GuestContext::GuestContext");
      }

Status GuestContext::set_up(const CapsetInfo &capset, uint32_t context_id, const ContextSetup &setup,
                            const ContextPages &pages)
{
    AV_SCOPE("GuestContext::set_up");
    platform_.require_irql_at_most(Irql::passive, "GuestContext::set_up");
    if (state_ != State::idle) return Status::invalid_state;
    if (setup.validate_against(capset) != Status::ok || !pages.complete()) return Status::invalid_parameter;
    sequence_.describe_process();
    SpinLockGuard guard(lock_);
    static_cast<void>(sequence_.begin_setup(context_id, setup, pages));
    pages_ = pages;
    fences_ = FenceProgress();
    order_ = setup.ring_order();
    doorbell_ = setup.doorbell();
    state_ = State::setting_up;
    return Status::ok;
}

Status GuestContext::next_request(uint8_t *bytes, size_t capacity, size_t &length)
{
    AV_SCOPE("GuestContext::next_request");
    platform_.require_irql_at_most(Irql::dispatch, "GuestContext::next_request");
    SpinLockGuard guard(lock_);
    return sequence_.next_request(bytes, capacity, length);
}

Status GuestContext::accept(const uint8_t *bytes, size_t length)
{
    AV_SCOPE("GuestContext::accept");
    platform_.require_irql_at_most(Irql::dispatch, "GuestContext::accept");
    SpinLockGuard guard(lock_);
    const Status status = sequence_.accept(bytes, length);
    if (sequence_.finished()) finish_sequence();
    return status;
}

void GuestContext::unanswered(bool sent)
{
    AV_SCOPE("GuestContext::unanswered");
    platform_.require_irql_at_most(Irql::dispatch, "GuestContext::unanswered");
    SpinLockGuard guard(lock_);
    sequence_.unanswered(sent);
    if (sequence_.finished()) finish_sequence();
}

void GuestContext::finish_sequence()
{
    AV_SCOPE("GuestContext::finish_sequence");
    if (state_ == State::tearing_down) {
        state_ = State::torn_down;
        return;
    }
    if (state_ != State::setting_up) return;
    if (sequence_.refused()) {
        state_ = State::failed;
        return;
    }
    static_cast<void>(submitter_.attach(pages_.ring_view(), order_, doorbell_));
    static_cast<void>(observer_.attach(pages_.fence_view()));
    state_ = State::established;
}

void GuestContext::kick()
{
    AV_SCOPE("GuestContext::kick");
    platform_.require_irql_at_most(Irql::dispatch, "GuestContext::kick");
    SpinLockGuard guard(lock_);
    if (state_ == State::established) submitter_.kick();
}

void GuestContext::kick_if_behind()
{
    AV_SCOPE("GuestContext::kick_if_behind");
    platform_.require_irql_at_most(Irql::dispatch, "GuestContext::kick_if_behind");
    SpinLockGuard guard(lock_);
    const uint8_t *const ring = pages_.ring_view();
    if (state_ != State::established || ring == nullptr) return;
    const uint64_t tail = __atomic_load_n(reinterpret_cast<const uint64_t *>(ring + 8u), __ATOMIC_ACQUIRE);
    const uint64_t head = __atomic_load_n(reinterpret_cast<const uint64_t *>(ring + 16u), __ATOMIC_ACQUIRE);
    if (head < tail) submitter_.kick();
}

Status GuestContext::submit(const SubmissionDescriptor &submission)
{
    AV_SCOPE("GuestContext::submit");
    platform_.require_irql_at_most(Irql::dispatch, "GuestContext::submit");
    SpinLockGuard guard(lock_);
    if (state_ != State::established) return Status::invalid_state;
    const Status status = submitter_.submit(submission);
    if (submitter_.failed()) {
        state_ = State::failed;
        tell_process(FaultCode::ring_header);
    }
    return status;
}

void GuestContext::user_mode_submits(uint64_t *progress)
{
    AV_SCOPE("GuestContext::user_mode_submits");
    platform_.require_irql_at_most(Irql::dispatch, "GuestContext::user_mode_submits");
    SpinLockGuard guard(lock_);
    progress_ = progress;
    submitter_.user_mode_publishes();
    fences_.user_mode_submits();
}

void GuestContext::driver_submits()
{
    AV_SCOPE("GuestContext::driver_submits");
    platform_.require_irql_at_most(Irql::dispatch, "GuestContext::driver_submits");
    SpinLockGuard guard(lock_);
    progress_ = nullptr;
    fences_.driver_submits();
}

bool GuestContext::forget_progress(const uint64_t *progress)
{
    AV_SCOPE("GuestContext::forget_progress");
    platform_.require_irql_at_most(Irql::dispatch, "GuestContext::forget_progress");
    SpinLockGuard guard(lock_);
    if (progress == nullptr || progress_ != progress) return false;
    progress_ = nullptr;
    fences_.driver_submits();
    return true;
}

Status GuestContext::serve()
{
    AV_SCOPE("GuestContext::serve");
    platform_.require_irql_at_most(Irql::dispatch, "GuestContext::serve");
    SpinLockGuard guard(lock_);
    if (state_ != State::established) return Status::invalid_state;
    const Status status = observer_.observe();
    if (observer_.failed()) {
        state_ = State::failed;
        tell_process(FaultCode::device_lost);
    }
    const bool lost = observer_.faulted() || observer_.failed();
    if (progress_ != nullptr) *progress_ = lost ? UINT64_MAX : fences_.completed_fence();
    return status;
}

Status GuestContext::tear_down()
{
    AV_SCOPE("GuestContext::tear_down");
    platform_.require_irql_at_most(Irql::dispatch, "GuestContext::tear_down");
    SpinLockGuard guard(lock_);
    if (state_ != State::established && state_ != State::failed) return Status::invalid_state;
    submitter_.detach();
    observer_.detach();
    if (sequence_.begin_teardown() == Status::ok) {
        state_ = State::tearing_down;
        return Status::ok;
    }
    sequence_.abandon();
    state_ = State::torn_down;
    return Status::ok;
}

void GuestContext::fail(FaultCode reason)
{
    AV_SCOPE("GuestContext::fail");
    platform_.require_irql_at_most(Irql::dispatch, "GuestContext::fail");
    SpinLockGuard guard(lock_);
    if (state_ != State::established) return;
    state_ = State::failed;
    tell_process(reason);
}

void GuestContext::tell_process(FaultCode reason)
{
    AV_SCOPE("GuestContext::tell_process");
    uint8_t *const ring = pages_.ring_view();
    if (ring == nullptr) return;
    __atomic_store_n(reinterpret_cast<uint32_t *>(ring + RingHeader::lost_at), static_cast<uint32_t>(reason),
                     __ATOMIC_RELEASE);
}

uint64_t GuestContext::next_begin() const
{
    AV_SCOPE("GuestContext::next_begin");
    uint64_t       tail = submitter_.tail();
    const uint8_t *ring = pages_.ring_view();
    if (ring == nullptr) return tail;
    const uint64_t header = __atomic_load_n(reinterpret_cast<const uint64_t *>(ring + 8u), __ATOMIC_ACQUIRE);
    return header > tail ? header : tail;
}

void GuestContext::abandon()
{
    AV_SCOPE("GuestContext::abandon");
    platform_.require_irql_at_most(Irql::dispatch, "GuestContext::abandon");
    SpinLockGuard guard(lock_);
    if (state_ == State::idle) return;
    submitter_.detach();
    observer_.detach();
    sequence_.abandon();
    state_ = State::torn_down;
}

Status GuestContext::release()
{
    AV_SCOPE("GuestContext::release");
    platform_.require_irql_at_most(Irql::passive, "GuestContext::release");
    if (state_ == State::idle) return Status::ok;
    if (state_ != State::torn_down) return Status::invalid_state;
    pages_ = ContextPages();
    state_ = State::idle;
    return Status::ok;
}

GuestContext::State GuestContext::state() const
{
    AV_SCOPE("GuestContext::state");
    return state_;
}
uint8_t            *GuestContext::ring() const
{
    AV_SCOPE("GuestContext::ring");
    return pages_.ring_view();
}
const uint8_t      *GuestContext::fence_page() const
{
    AV_SCOPE("GuestContext::fence_page");
    return pages_.fence_view();
}
uint64_t            GuestContext::tail() const
{
    AV_SCOPE("GuestContext::tail");
    return submitter_.tail();
}
uint64_t            GuestContext::completed() const
{
    AV_SCOPE("GuestContext::completed");
    return observer_.completed();
}
uint64_t            GuestContext::packets() const
{
    AV_SCOPE("GuestContext::packets");
    return observer_.packets();
}
uint64_t            GuestContext::raised() const
{
    AV_SCOPE("GuestContext::raised");
    return fences_.raised();
}
bool                GuestContext::faulted() const
{
    AV_SCOPE("GuestContext::faulted");
    return observer_.faulted();
}
uint32_t            GuestContext::fault_code() const
{
    AV_SCOPE("GuestContext::fault_code");
    return observer_.fault_code();
}

bool GuestContext::invariants_hold() const
{
    AV_SCOPE("GuestContext::invariants_hold");
    if (state_ == State::idle) return !pages_.complete();
    return pages_.complete() && (state_ != State::established || (submitter_.attached() && observer_.attached()));
}

}
