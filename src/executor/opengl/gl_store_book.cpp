#include "executor/opengl/gl_store_book.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/opengl/gl_group_books.hpp"
#include "executor/opengl/gl_pinned_pages.hpp"

namespace av {

GlStoreBook::GlStoreBook(BlockSource &blocks)
    : own_(blocks), stores_(&own_), pins_(nullptr), group_(nullptr), books_(nullptr), refused_(blocks, Pool::paged),
      store_{}, buffer_(0u), made_(0u), open_(false), spare_(false)
{
    AV_SCOPE("GlStoreBook::GlStoreBook");
    own_.enter();
}

void GlStoreBook::join(GlBufferStores &group, GlPinnedPages *pins)
{
    AV_SCOPE("GlStoreBook::join");
    pins_ = pins;
    if (stores_ == &group) return;
    leave();
    stores_ = &group;
    group.enter();
}

void GlStoreBook::part()
{
    AV_SCOPE("GlStoreBook::part");
    leave();
    stores_ = &own_;
    pins_ = nullptr;
    own_.enter();
}

void GlStoreBook::charge_to(GlGroupBooks &group, GlVramBooks &books)
{
    AV_SCOPE("GlStoreBook::charge_to");
    group_ = &group;
    books_ = &books;
}

// The refusals name buffers of the group being left, whose names another group may give out again.
void GlStoreBook::leave()
{
    AV_SCOPE("GlStoreBook::leave");
    drop();
    stores_->leave();
    refused_.clear();
    spare_ = false;
}

// Before the driver runs the call: whichever verdict it reaches has room to be recorded, and a call without that room
// is refused before it runs. A refusal's room is kept ahead (note_refusal), so a call makes it only when that failed.
Status GlStoreBook::open(uint32_t buffer, const GlBufferStores::Store &store)
{
    AV_SCOPE("GlStoreBook::open");
    drop();
    if (!spare_) spare_ = refused_.reserve(refused_.count() + 1u) == Status::ok;
    if (!spare_) return Status::no_memory;
    const Status room = stores_->room();
    if (room != Status::ok) return room;
    buffer_ = buffer;
    store_ = store;
    open_ = true;
    return Status::ok;
}

void GlStoreBook::settle(uint32_t verdict)
{
    AV_SCOPE("GlStoreBook::settle");
    if (!open_) return;
    open_ = false;
    made_ = verdict == 0u ? buffer_ : 0u;
    if (verdict != 0u) return note_refusal();
    const GlBufferStores::Kind replaced = stores_->keep(buffer_, store_);
    if (replaced == GlBufferStores::Kind::pinned && pins_ != nullptr) pins_->end(1, &buffer_);
    // The buffer's charge becomes the new store's: glBufferData's and glBufferStorage's is the call's own, which the
    // guard keeps in the books this context charges once this verdict is recorded, so the books of any other context
    // the replaced store was charged to give it back; a memory object's, a pin's or a slice's pages are the guest's or
    // another API's, so the store charges nothing and the one it replaced gives its charge back wherever it was made.
    const bool charges = store_.kind_ == GlBufferStores::Kind::data || store_.kind_ == GlBufferStores::Kind::storage;
    if (group_ != nullptr && charges) group_->forget_except(*books_, GlVramBooks::Kind::buffer, buffer_);
    else if (group_ != nullptr) group_->forget(GlVramBooks::Kind::buffer, 1u, &buffer_);
    if (refused_.count() != 0u) static_cast<void>(refused_.erase(buffer_));
}

void GlStoreBook::note_refusal()
{
    AV_SCOPE("GlStoreBook::note_refusal");
    uint32_t slot = 0u;
    if (refused_.find(buffer_) != nullptr) return;
    static_cast<void>(refused_.insert(buffer_, 1u, slot));
    spare_ = refused_.reserve(refused_.count() + 1u) == Status::ok;
}

// A call opened and never judged did not reach the driver, so it made nothing and refused nothing.
void GlStoreBook::drop()
{
    AV_SCOPE("GlStoreBook::drop");
    made_ = 0u;
    open_ = false;
}

bool GlStoreBook::pending() const
{
    AV_SCOPE("GlStoreBook::pending");
    return open_;
}

bool GlStoreBook::answer(uint32_t buffer, GlBufferStores::Store &store, bool &refused)
{
    AV_SCOPE("GlStoreBook::answer");
    refused = refused_.find(buffer) != nullptr;
    return stores_->find(buffer, store);
}

// A store the share group holds is a buffer's that no context has deleted since.
bool GlStoreBook::holds(uint32_t buffer)
{
    AV_SCOPE("GlStoreBook::holds");
    GlBufferStores::Store store = {};
    return stores_->find(buffer, store);
}

// The buffer the last store call made storage for, when the GL took it and nothing that allocates ran since: the pieces of
// its data the guest sends after it (StoreData) belong there, and a refused call's belong nowhere.
bool GlStoreBook::made(uint32_t &buffer) const
{
    AV_SCOPE("GlStoreBook::made");
    buffer = made_;
    return made_ != 0u;
}

// A pin a context makes outside a share group has nothing to keep its pages, so none is made there.
Status GlStoreBook::room_for_pin()
{
    AV_SCOPE("GlStoreBook::room_for_pin");
    return pins_ != nullptr ? pins_->room() : Status::not_supported;
}

// After the pin's call: the reference on its pages is kept when the GL took the pin, and given back otherwise.
void GlStoreBook::keep_pin(SourceMemory &pages)
{
    AV_SCOPE("GlStoreBook::keep_pin");
    if (made_ != 0u) pins_->pin(made_, pages);
    else pins_->give_back(pages);
}

void GlStoreBook::forget(int32_t count, const uint32_t *buffers)
{
    AV_SCOPE("GlStoreBook::forget");
    if (buffers == nullptr) return;
    stores_->forget(count, buffers);
    if (pins_ != nullptr) pins_->end(count, buffers);
    for (int32_t at = 0; at < count; at++) {
        static_cast<void>(refused_.erase(buffers[at]));
        if (buffers[at] == made_) made_ = 0u;
    }
}

bool GlStoreBook::invariants_hold()
{
    AV_SCOPE("GlStoreBook::invariants_hold");
    return (stores_ == &own_ || own_.count() == 0u) && refused_.invariants_hold() && stores_->invariants_hold();
}

}
