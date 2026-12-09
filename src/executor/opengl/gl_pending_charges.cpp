#include "executor/opengl/gl_pending_charges.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/opengl/gl_group_books.hpp"

namespace av {

GlPendingCharges::GlPendingCharges()
    : group_(nullptr), books_(nullptr), rows_{}, count_(0u), marked_name_(0u), marked_texel_(0u), marked_(false),
      marked_sparse_(false)
{
    AV_SCOPE("GlPendingCharges::GlPendingCharges");
}

// A command whose charges are still pending when the next one begins never reached the driver, so they go back.
void GlPendingCharges::begin(GlGroupBooks &group, GlVramBooks &books)
{
    AV_SCOPE("GlPendingCharges::begin");
    undo();
    group_ = &group;
    books_ = &books;
}

bool GlPendingCharges::raise(GlVramBooks::Kind kind, uint32_t name, uint32_t slot, uint64_t bytes)
{
    AV_SCOPE("GlPendingCharges::raise");
    if (books_ == nullptr || count_ == most_rows) return false;
    uint64_t before = 0u;
    if (!books_->raise(kind, name, slot, bytes, before)) return false;
    if (before != bytes || (bytes == 0u && group_->row(kind, name, slot) != 0u))
        rows_[count_++] = Row{kind, name, slot, before, bytes};
    return true;
}

void GlPendingCharges::mark(uint32_t name, bool sparse, uint64_t texel_bytes)
{
    AV_SCOPE("GlPendingCharges::mark");
    marked_ = true;
    marked_name_ = name;
    marked_sparse_ = sparse;
    marked_texel_ = texel_bytes;
}

// Each row holds the larger of its two sizes, so settling it either way only gives back, which no ledger refuses.
void GlPendingCharges::keep()
{
    AV_SCOPE("GlPendingCharges::keep");
    for (uint32_t at = 0u; at < count_; at++)
        group_->keep(*books_, rows_[at].kind_, rows_[at].name_, rows_[at].slot_, rows_[at].after_);
    if (marked_ && marked_sparse_) books_->make_sparse(marked_name_, marked_texel_);
    else if (marked_) books_->make_dense(marked_name_);
    clear();
}

void GlPendingCharges::undo()
{
    AV_SCOPE("GlPendingCharges::undo");
    for (uint32_t at = 0u; at < count_; at++)
        static_cast<void>(books_->charge(rows_[at].kind_, rows_[at].name_, rows_[at].slot_, rows_[at].before_));
    clear();
}

void GlPendingCharges::clear()
{
    AV_SCOPE("GlPendingCharges::clear");
    for (uint32_t at = 0u; at < count_; at++) rows_[at] = Row{};
    count_ = 0u;
    marked_ = false;
    marked_name_ = 0u;
    marked_texel_ = 0u;
    marked_sparse_ = false;
}

bool GlPendingCharges::pending() const
{
    AV_SCOPE("GlPendingCharges::pending");
    return count_ != 0u || marked_;
}

bool GlPendingCharges::invariants_hold() const
{
    AV_SCOPE("GlPendingCharges::invariants_hold");
    if (count_ > most_rows || (count_ != 0u && (books_ == nullptr || group_ == nullptr))) return false;
    for (uint32_t at = 0u; at < count_; at++)
        if (rows_[at].before_ == rows_[at].after_ && rows_[at].after_ != 0u) return false;
    return marked_ || (marked_name_ == 0u && marked_texel_ == 0u && !marked_sparse_);
}

}
