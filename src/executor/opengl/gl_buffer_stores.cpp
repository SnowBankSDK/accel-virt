#include "executor/opengl/gl_buffer_stores.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

GlBufferStores::GlBufferStores(BlockSource &blocks)
    : lock_(), stores_(blocks, Pool::paged), promised_(0u), members_(0u)
{
    AV_SCOPE("GlBufferStores::GlBufferStores");
}

void GlBufferStores::enter()
{
    AV_SCOPE("GlBufferStores::enter");
    lock_.acquire();
    members_++;
    lock_.release();
}

// The buffers belong to the share group, so their stores are forgotten only once its last context leaves.
void GlBufferStores::leave()
{
    AV_SCOPE("GlBufferStores::leave");
    lock_.acquire();
    if (members_ != 0u && --members_ == 0u) {
        stores_.clear();
        promised_ = 0u;
    }
    lock_.release();
}

// Room for every row promised and not yet kept, so another context's store between a promise and its keep cannot take
// the room this one was promised.
Status GlBufferStores::promise()
{
    AV_SCOPE("GlBufferStores::promise");
    lock_.acquire();
    const Status reserved = stores_.reserve(stores_.count() + promised_ + 1u);
    if (reserved == Status::ok) promised_++;
    lock_.release();
    return reserved;
}

void GlBufferStores::keep(uint32_t buffer, const Store &store)
{
    AV_SCOPE("GlBufferStores::keep");
    lock_.acquire();
    if (promised_ != 0u) promised_--;
    Store *const held = stores_.find(buffer);
    uint32_t     slot = 0u;
    if (held != nullptr) *held = store;
    else static_cast<void>(stores_.insert(buffer, store, slot));
    lock_.release();
}

void GlBufferStores::withdraw()
{
    AV_SCOPE("GlBufferStores::withdraw");
    lock_.acquire();
    if (promised_ != 0u) promised_--;
    lock_.release();
}

bool GlBufferStores::find(uint32_t buffer, Store &store)
{
    AV_SCOPE("GlBufferStores::find");
    lock_.acquire();
    const Store *const held = stores_.find(buffer);
    if (held != nullptr) store = *held;
    lock_.release();
    return held != nullptr;
}

void GlBufferStores::forget(int32_t count, const uint32_t *buffers)
{
    AV_SCOPE("GlBufferStores::forget");
    if (buffers == nullptr) return;
    lock_.acquire();
    for (int32_t at = 0; at < count; at++) static_cast<void>(stores_.erase(buffers[at]));
    lock_.release();
}

uint32_t GlBufferStores::count()
{
    AV_SCOPE("GlBufferStores::count");
    lock_.acquire();
    const uint32_t stored = stores_.count();
    lock_.release();
    return stored;
}

bool GlBufferStores::invariants_hold()
{
    AV_SCOPE("GlBufferStores::invariants_hold");
    lock_.acquire();
    bool rows = true;
    stores_.for_each([&rows](uint32_t, const Store &store) {
        const bool known = store.kind_ >= Kind::data && store.kind_ <= Kind::pinned;
        const bool as_data = store.kind_ == Kind::data || store.kind_ == Kind::pinned;
        rows = rows && known && (!as_data || store.flags_ == data_flags) &&
               (store.kind_ != Kind::memory || store.flags_ == 0u);
    });
    const bool held = rows && stores_.invariants_hold() && (members_ != 0u || (stores_.count() == 0u && promised_ == 0u));
    lock_.release();
    return held;
}

}
