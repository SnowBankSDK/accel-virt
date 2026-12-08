#include "executor/opengl/gl_shared_fences.hpp"

#include "core/trace/function_scope.hpp"

#include <time.h>

namespace av {

GlSharedFences::GlSharedFences() : lock_(), entries_{}, next_(0u), count_(0u)
{
    AV_SCOPE("GlSharedFences::GlSharedFences");
}

// A free row is taken first; a full table drops its oldest row nobody borrows, whose sync stays its owner's.
void GlSharedFences::publish(uint64_t token, void *fence)
{
    AV_SCOPE("GlSharedFences::publish");
    if (token == 0u || fence == nullptr) return;
    lock_.acquire();
    uint32_t chosen = most_fences;
    for (uint32_t step = 0u; step < most_fences; step++) {
        const uint32_t at = (next_ + step) % most_fences;
        if (entries_[at].fence_ == nullptr) {
            chosen = at;
            break;
        }
        if (chosen == most_fences && entries_[at].borrowers_ == 0u) chosen = at;
    }
    if (chosen != most_fences) {
        if (entries_[chosen].fence_ == nullptr) count_++;
        entries_[chosen] = Entry{token, fence, 0u};
        next_ = (chosen + 1u) % most_fences;
    }
    lock_.release();
}

// Returns whether the owner deletes the sync now; a borrowed sync is unlisted and its last borrower deletes it.
bool GlSharedFences::withdraw(void *fence)
{
    AV_SCOPE("GlSharedFences::withdraw");
    if (fence == nullptr) return true;
    bool now = true;
    lock_.acquire();
    for (Entry &entry : entries_) {
        if (entry.fence_ != fence) continue;
        if (entry.borrowers_ == 0u) {
            empty(entry);
            continue;
        }
        entry.token_ = 0u;
        now = false;
    }
    lock_.release();
    return now;
}

void *GlSharedFences::borrow(uint64_t token, uint64_t nanoseconds)
{
    AV_SCOPE("GlSharedFences::borrow");
    constexpr uint64_t step = 200000u;
    uint64_t           waited = 0u;
    for (;;) {
        void *const lent = lend(token);
        if (lent != nullptr || waited >= nanoseconds) return lent;
        const timespec pause{0, static_cast<long>(step)};
        nanosleep(&pause, nullptr);
        waited += step;
    }
}

void *GlSharedFences::lend(uint64_t token)
{
    AV_SCOPE("GlSharedFences::lend");
    if (token == 0u) return nullptr;
    void *lent = nullptr;
    lock_.acquire();
    for (Entry &entry : entries_) {
        if (entry.token_ != token) continue;
        entry.borrowers_++;
        lent = entry.fence_;
        break;
    }
    lock_.release();
    return lent;
}

// Returns whether the caller, the last borrower of a sync its owner withdrew, deletes it.
bool GlSharedFences::give_back(void *fence)
{
    AV_SCOPE("GlSharedFences::give_back");
    if (fence == nullptr) return false;
    bool last = false;
    lock_.acquire();
    for (Entry &entry : entries_) {
        if (entry.fence_ != fence || entry.borrowers_ == 0u) continue;
        entry.borrowers_--;
        last = entry.borrowers_ == 0u && entry.token_ == 0u;
        if (last) empty(entry);
        break;
    }
    lock_.release();
    return last;
}

void GlSharedFences::empty(Entry &entry)
{
    AV_SCOPE("GlSharedFences::empty");
    entry = Entry{0u, nullptr, 0u};
    if (count_ != 0u) count_--;
}

uint32_t GlSharedFences::count()
{
    AV_SCOPE("GlSharedFences::count");
    lock_.acquire();
    const uint32_t held = count_;
    lock_.release();
    return held;
}

bool GlSharedFences::invariants_hold()
{
    AV_SCOPE("GlSharedFences::invariants_hold");
    lock_.acquire();
    uint32_t live = 0u;
    bool     sound = true;
    for (const Entry &entry : entries_) {
        if (entry.fence_ == nullptr && (entry.token_ != 0u || entry.borrowers_ != 0u)) sound = false;
        if (entry.fence_ != nullptr && entry.token_ == 0u && entry.borrowers_ == 0u) sound = false;
        if (entry.fence_ != nullptr) live++;
    }
    sound = sound && live == count_ && next_ < most_fences;
    lock_.release();
    return sound;
}

}
