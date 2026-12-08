#include "executor/opengl/gl_fence_loans.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/opengl/gl_shared_fences.hpp"

namespace av {

GlFenceLoans::GlFenceLoans(const glproto::RealGl &gl) : gl_(gl), shared_(nullptr), loans_{}, count_(0u)
{
    AV_SCOPE("GlFenceLoans::GlFenceLoans");
}

void GlFenceLoans::join(GlSharedFences *shared)
{
    AV_SCOPE("GlFenceLoans::join");
    settle();
    shared_ = shared;
}

void *GlFenceLoans::borrow(uint64_t token, uint64_t nanoseconds)
{
    AV_SCOPE("GlFenceLoans::borrow");
    if (shared_ == nullptr || count_ == most_loans) return nullptr;
    void *const lent = shared_->borrow(token, nanoseconds);
    if (lent != nullptr) loans_[count_++] = lent;
    return lent;
}

// The context is current while it settles, and a sync is a share-group object, so the last borrower of a sync its
// owner let go of deletes it here.
void GlFenceLoans::settle()
{
    AV_SCOPE("GlFenceLoans::settle");
    for (uint32_t at = 0u; at < count_; at++) {
        if (shared_ != nullptr && shared_->give_back(loans_[at]) && gl_.glDeleteSync != nullptr)
            gl_.glDeleteSync(static_cast<GLsync>(loans_[at]));
        loans_[at] = nullptr;
    }
    count_ = 0u;
}

uint32_t GlFenceLoans::count() const
{
    AV_SCOPE("GlFenceLoans::count");
    return count_;
}

bool GlFenceLoans::invariants_hold() const
{
    AV_SCOPE("GlFenceLoans::invariants_hold");
    if (count_ > most_loans || (count_ != 0u && shared_ == nullptr)) return false;
    for (uint32_t at = 0u; at < most_loans; at++)
        if ((loans_[at] != nullptr) != (at < count_)) return false;
    return true;
}

}
