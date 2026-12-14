#include "executor/sharing/early_releases.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

EarlyReleases::EarlyReleases()
    : domains_{}, ids_{}, next_(0u), waiting_(0u), noted_(0u), taken_(0u), displaced_(0u)
{
    AV_SCOPE("EarlyReleases::EarlyReleases");
}

// An id of 0 marks a free place: the kernel never mints it. A full table gives up its oldest entry, whose id then
// leaks if it is published after all.
void EarlyReleases::note(uint32_t domain, uint64_t id)
{
    AV_SCOPE("EarlyReleases::note");
    if (id == 0u) return;
    noted_++;
    if (ids_[next_] != 0u) {
        displaced_++;
        waiting_--;
    }
    domains_[next_] = domain;
    ids_[next_] = id;
    next_ = (next_ + 1u) % capacity;
    waiting_++;
}

bool EarlyReleases::take(uint32_t domain, uint64_t id)
{
    AV_SCOPE("EarlyReleases::take");
    if (id == 0u || waiting_ == 0u) return false;
    for (uint32_t at = 0u; at < capacity; at++) {
        if (ids_[at] != id || domains_[at] != domain) continue;
        ids_[at] = 0u;
        waiting_--;
        taken_++;
        return true;
    }
    return false;
}

void EarlyReleases::forget_domain(uint32_t domain)
{
    AV_SCOPE("EarlyReleases::forget_domain");
    for (uint32_t at = 0u; at < capacity; at++) {
        if (ids_[at] == 0u || domains_[at] != domain) continue;
        ids_[at] = 0u;
        waiting_--;
    }
}

uint32_t EarlyReleases::waiting() const
{
    AV_SCOPE("EarlyReleases::waiting");
    return waiting_;
}

uint64_t EarlyReleases::noted() const
{
    AV_SCOPE("EarlyReleases::noted");
    return noted_;
}

uint64_t EarlyReleases::taken() const
{
    AV_SCOPE("EarlyReleases::taken");
    return taken_;
}

uint64_t EarlyReleases::displaced() const
{
    AV_SCOPE("EarlyReleases::displaced");
    return displaced_;
}

bool EarlyReleases::invariants_hold() const
{
    AV_SCOPE("EarlyReleases::invariants_hold");
    uint32_t held = 0u;
    for (uint32_t at = 0u; at < capacity; at++)
        if (ids_[at] != 0u) held++;
    return held == waiting_ && next_ < capacity && taken_ + displaced_ <= noted_;
}

}
