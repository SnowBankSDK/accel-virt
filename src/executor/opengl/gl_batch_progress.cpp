#include "executor/opengl/gl_batch_progress.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/eventfd_wake.hpp"
#include "executor/shim/gl_native_fences.hpp"

#include <poll.h>
#include <unistd.h>

namespace av {

namespace {

constexpr uint32_t gl_sync_gpu_commands_complete = 0x9117u;
constexpr uint32_t gl_sync_flush_commands_bit = 0x1u;
constexpr uint32_t gl_timeout_expired = 0x911Bu;
constexpr uint32_t gl_wait_failed = 0x911Du;

}

GlBatchProgress::GlBatchProgress(const glproto::RealGl &gl, const GlNativeFences &natives, EventfdWake &wake)
    : gl_(gl), natives_(natives), wake_(wake), pending_{}, first_(0u), count_(0u), marked_(0u), reached_(0u), clock_(),
      passed_(0u), owed_(false)
{
    AV_SCOPE("GlBatchProgress::GlBatchProgress");
}

bool GlBatchProgress::glsync_fences() const
{
    AV_SCOPE("GlBatchProgress::glsync_fences");
    return gl_.glFenceSync != nullptr && gl_.glClientWaitSync != nullptr && gl_.glDeleteSync != nullptr;
}

bool GlBatchProgress::fences() const
{
    AV_SCOPE("GlBatchProgress::fences");
    return natives_.available() || glsync_fences();
}

void GlBatchProgress::drop(Pending &row)
{
    AV_SCOPE("GlBatchProgress::drop");
    if (row.sync_ != nullptr && gl_.glDeleteSync != nullptr) gl_.glDeleteSync(static_cast<GLsync>(row.sync_));
    if (row.fd_ >= 0) close(row.fd_);
    row = Pending{nullptr, -1, false, 0u, 0u};
}

bool GlBatchProgress::signalled(const Pending &row) const
{
    AV_SCOPE("GlBatchProgress::signalled");
    if (row.fd_ >= 0) {
        pollfd waiting = {row.fd_, POLLIN, 0};
        return poll(&waiting, 1u, 0) != 0;
    }
    const uint32_t waited = gl_.glClientWaitSync(static_cast<GLsync>(row.sync_), gl_sync_flush_commands_bit, 0u);
    return waited != gl_timeout_expired && waited != gl_wait_failed;
}

// The context issued GL work no fence covers yet.
void GlBatchProgress::owe()
{
    AV_SCOPE("GlBatchProgress::owe");
    __atomic_store_n(&owed_, true, __ATOMIC_RELEASE);
}

// The time is read before the fence is made, so the fence covers every call issued before it. Nothing is owed once the
// new mark is published.
void GlBatchProgress::fence()
{
    AV_SCOPE("GlBatchProgress::fence");
    if (!fences()) return;
    const uint64_t made_at = clock_.now_nanoseconds();
    Pending        made = {nullptr, natives_.make(), false, marked_ + 1u, made_at};
    if (made.fd_ >= 0) {
        made.watched_ = wake_.watch_descriptor(made.fd_);
    } else {
        if (!glsync_fences()) return;
        made.sync_ = gl_.glFenceSync(gl_sync_gpu_commands_complete, 0u);
        if (made.sync_ == nullptr) {
            if (gl_.glGetError != nullptr) static_cast<void>(gl_.glGetError());
            return;
        }
    }
    if (count_ == most_pending) {
        Pending &newest = pending_[(first_ + count_ - 1u) % most_pending];
        drop(newest);
        newest = made;
    } else {
        pending_[(first_ + count_) % most_pending] = made;
        count_++;
    }
    __atomic_store_n(&marked_, made.mark_, __ATOMIC_RELEASE);
    __atomic_store_n(&owed_, false, __ATOMIC_RELEASE);
}

bool GlBatchProgress::settle()
{
    AV_SCOPE("GlBatchProgress::settle");
    while (count_ != 0u) {
        Pending &oldest = pending_[first_];
        if (!signalled(oldest)) break;
        __atomic_store_n(&passed_, oldest.made_at_, __ATOMIC_RELEASE);
        __atomic_store_n(&reached_, oldest.mark_, __ATOMIC_RELEASE);
        drop(oldest);
        first_ = (first_ + 1u) % most_pending;
        count_--;
    }
    return count_ != 0u;
}

bool GlBatchProgress::polled() const
{
    AV_SCOPE("GlBatchProgress::polled");
    for (uint32_t at = 0u; at < count_; at++)
        if (!pending_[(first_ + at) % most_pending].watched_) return true;
    return false;
}

void GlBatchProgress::release()
{
    AV_SCOPE("GlBatchProgress::release");
    while (count_ != 0u) {
        drop(pending_[first_]);
        first_ = (first_ + 1u) % most_pending;
        count_--;
    }
    finished();
}

// The context's work is no longer waited for: unreached fences are dropped unread and stand reached, so nothing waits on
// them, but whether the work they stood for finished stays unknown: no later moment is covered until a fence made
// afterwards is reached.
void GlBatchProgress::forget()
{
    AV_SCOPE("GlBatchProgress::forget");
    const bool unknown = count_ != 0u || __atomic_load_n(&owed_, __ATOMIC_ACQUIRE);
    while (count_ != 0u) {
        Pending &oldest = pending_[first_];
        if (oldest.fd_ >= 0) close(oldest.fd_);
        oldest = Pending{nullptr, -1, false, 0u, 0u};
        first_ = (first_ + 1u) % most_pending;
        count_--;
    }
    __atomic_store_n(&reached_, __atomic_load_n(&marked_, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
    if (unknown) __atomic_store_n(&owed_, true, __ATOMIC_RELEASE);
}

// The context's work is done: its fences stand reached and nothing is owed.
void GlBatchProgress::finished()
{
    AV_SCOPE("GlBatchProgress::finished");
    __atomic_store_n(&passed_, clock_.now_nanoseconds(), __ATOMIC_RELEASE);
    __atomic_store_n(&reached_, __atomic_load_n(&marked_, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
    __atomic_store_n(&owed_, false, __ATOMIC_RELEASE);
}

uint64_t GlBatchProgress::next() const
{
    AV_SCOPE("GlBatchProgress::next");
    return __atomic_load_n(&marked_, __ATOMIC_ACQUIRE) + 1u;
}

uint64_t GlBatchProgress::reached() const
{
    AV_SCOPE("GlBatchProgress::reached");
    return __atomic_load_n(&reached_, __ATOMIC_ACQUIRE);
}

uint64_t GlBatchProgress::marked() const
{
    AV_SCOPE("GlBatchProgress::marked");
    return __atomic_load_n(&marked_, __ATOMIC_ACQUIRE);
}

// Every GL call the context issued before `moment` has finished: a fence made after it was reached, or nothing is owed
// and every fence made was reached. Another context's thread asks, so each state is read as its writer published it,
// the reached mark before the made one: equal, they show every fence made by the later read reached.
bool GlBatchProgress::covers(uint64_t moment) const
{
    AV_SCOPE("GlBatchProgress::covers");
    if (__atomic_load_n(&passed_, __ATOMIC_ACQUIRE) > moment) return true;
    if (__atomic_load_n(&owed_, __ATOMIC_ACQUIRE)) return false;
    const uint64_t reached_then = reached();
    return reached_then == marked();
}

bool GlBatchProgress::pending() const
{
    AV_SCOPE("GlBatchProgress::pending");
    return reached() < marked();
}

bool GlBatchProgress::invariants_hold() const
{
    AV_SCOPE("GlBatchProgress::invariants_hold");
    if (count_ > most_pending || first_ >= most_pending || reached_ > marked_) return false;
    uint64_t previous = reached_;
    for (uint32_t at = 0u; at < count_; at++) {
        const Pending &row = pending_[(first_ + at) % most_pending];
        if ((row.sync_ == nullptr) == (row.fd_ < 0) || row.mark_ <= previous || row.mark_ > marked_) return false;
        previous = row.mark_;
    }
    return previous == marked_ && (count_ == 0u) == (reached_ == marked_);
}

}
