#include "executor/opengl/gl_group_books.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

GlGroupBooks::GlGroupBooks(GlVramBooks &shared) : lock_(), shared_(shared), others_{}, count_(0u)
{
    AV_SCOPE("GlGroupBooks::GlGroupBooks");
}

// The books a member charges: the group's when they draw on its ledgers, else its own, which it entered with them. A
// group has no more members than most_members, so its own books always find room here.
GlVramBooks &GlGroupBooks::join(GlVramBooks &own, ByteLedger *vram, ByteLedger *host)
{
    AV_SCOPE("GlGroupBooks::join");
    if (shared_.enter(vram, host)) return shared_;
    lock_.acquire();
    if (count_ < most_members) others_[count_++] = &own;
    lock_.release();
    return own;
}

void GlGroupBooks::part(GlVramBooks &books)
{
    AV_SCOPE("GlGroupBooks::part");
    drop(books);
    books.leave();
}

void GlGroupBooks::abandon(GlVramBooks &books)
{
    AV_SCOPE("GlGroupBooks::abandon");
    drop(books);
    books.abandon();
}

void GlGroupBooks::drop(const GlVramBooks &books)
{
    AV_SCOPE("GlGroupBooks::drop");
    lock_.acquire();
    for (uint32_t at = 0u; at < count_; at++) {
        if (others_[at] != &books) continue;
        others_[at] = others_[--count_];
        others_[count_] = nullptr;
        break;
    }
    lock_.release();
}

// The row is the holder's from now on; the same row in any other books was the object's before and is given back.
// Settling it only gives back, which no ledger refuses.
void GlGroupBooks::keep(GlVramBooks &holder, GlVramBooks::Kind kind, uint32_t name, uint32_t slot, uint64_t bytes)
{
    AV_SCOPE("GlGroupBooks::keep");
    lock_.acquire();
    static_cast<void>(holder.charge(kind, name, slot, bytes));
    if (&holder != &shared_) static_cast<void>(shared_.charge(kind, name, slot, 0u));
    for (uint32_t at = 0u; at < count_; at++)
        if (others_[at] != &holder) static_cast<void>(others_[at]->charge(kind, name, slot, 0u));
    lock_.release();
}

void GlGroupBooks::forget(GlVramBooks::Kind kind, uint64_t count, const uint32_t *names)
{
    AV_SCOPE("GlGroupBooks::forget");
    lock_.acquire();
    shared_.forget(kind, count, names);
    for (uint32_t at = 0u; at < count_; at++) others_[at]->forget(kind, count, names);
    lock_.release();
}

void GlGroupBooks::forget_except(const GlVramBooks &holder, GlVramBooks::Kind kind, uint32_t name)
{
    AV_SCOPE("GlGroupBooks::forget_except");
    lock_.acquire();
    if (&holder != &shared_) shared_.forget(kind, 1u, &name);
    for (uint32_t at = 0u; at < count_; at++)
        if (others_[at] != &holder) others_[at]->forget(kind, 1u, &name);
    lock_.release();
}

// A row of no bytes is held by no books, so the first books holding one hold the object's.
uint64_t GlGroupBooks::row(GlVramBooks::Kind kind, uint32_t name, uint32_t slot)
{
    AV_SCOPE("GlGroupBooks::row");
    lock_.acquire();
    uint64_t bytes = shared_.row(kind, name, slot);
    for (uint32_t at = 0u; at < count_ && bytes == 0u; at++) bytes = others_[at]->row(kind, name, slot);
    lock_.release();
    return bytes;
}

bool GlGroupBooks::texel_of(uint32_t name, uint64_t &bytes)
{
    AV_SCOPE("GlGroupBooks::texel_of");
    lock_.acquire();
    bool sparse = shared_.texel_of(name, bytes);
    for (uint32_t at = 0u; at < count_ && !sparse; at++) sparse = others_[at]->texel_of(name, bytes);
    lock_.release();
    return sparse;
}

uint32_t GlGroupBooks::books()
{
    AV_SCOPE("GlGroupBooks::books");
    lock_.acquire();
    const uint32_t held = count_ + 1u;
    lock_.release();
    return held;
}

bool GlGroupBooks::invariants_hold()
{
    AV_SCOPE("GlGroupBooks::invariants_hold");
    lock_.acquire();
    bool sound = count_ <= most_members;
    for (uint32_t at = 0u; at < most_members && sound; at++) {
        sound = (at < count_) == (others_[at] != nullptr) && others_[at] != &shared_;
        for (uint32_t later = at + 1u; later < count_ && sound; later++) sound = others_[later] != others_[at];
    }
    lock_.release();
    return sound;
}

}
