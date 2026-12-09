#include "executor/opengl/gl_buffer_stores.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

GlBufferStores::GlBufferStores(BlockSource &blocks)
    : lock_(), stores_(blocks, Pool::paged), members_(0u), room_(false)
{
    AV_SCOPE("GlBufferStores::GlBufferStores");
}

void GlBufferStores::enter()
{
    AV_SCOPE("GlBufferStores::enter");
    lock_.acquire();
    members_++;
    __atomic_store_n(&room_, false, __ATOMIC_RELEASE);
    lock_.release();
}

// The buffers belong to the share group, so their stores are forgotten only once its last context leaves.
void GlBufferStores::leave()
{
    AV_SCOPE("GlBufferStores::leave");
    lock_.acquire();
    if (members_ != 0u && --members_ == 0u) {
        stores_.clear();
        __atomic_store_n(&room_, false, __ATOMIC_RELEASE);
    }
    lock_.release();
}

// A call asks the lock only when the room kept ahead could not be made: then it tries again, and is refused when it
// still cannot.
Status GlBufferStores::room()
{
    AV_SCOPE("GlBufferStores::room");
    if (__atomic_load_n(&room_, __ATOMIC_ACQUIRE)) return Status::ok;
    lock_.acquire();
    spare_locked();
    const bool spared = __atomic_load_n(&room_, __ATOMIC_RELAXED);
    lock_.release();
    return spared ? Status::ok : Status::no_memory;
}

// A call that found room keeps its row in it, and a new row takes the room again for the next call. The kind of the store
// it replaced is answered, since a pin's pages are given up with it.
GlBufferStores::Kind GlBufferStores::keep(uint32_t buffer, const Store &store)
{
    AV_SCOPE("GlBufferStores::keep");
    lock_.acquire();
    Store *const held = stores_.find(buffer);
    const Kind   replaced = held != nullptr ? held->kind_ : Kind::none;
    uint32_t     slot = 0u;
    if (held != nullptr) *held = store;
    else if (stores_.insert(buffer, store, slot) == Status::ok) spare_locked();
    lock_.release();
    return replaced;
}

// Each member's next call fits in what this reserves, so a member that found room before another's row took it still
// has its own.
void GlBufferStores::spare_locked()
{
    AV_SCOPE("GlBufferStores::spare_locked");
    const bool spared = stores_.reserve(stores_.count() + members_) == Status::ok;
    __atomic_store_n(&room_, spared, __ATOMIC_RELEASE);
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
        const bool known = store.kind_ >= Kind::data && store.kind_ <= Kind::slice;
        const bool as_data = store.kind_ == Kind::data || store.kind_ == Kind::pinned;
        rows = rows && known && (!as_data || store.flags_ == data_flags) &&
               (store.kind_ != Kind::memory || store.flags_ == 0u);
    });
    const bool held = rows && stores_.invariants_hold() && (members_ != 0u || stores_.count() == 0u);
    lock_.release();
    return held;
}

}
