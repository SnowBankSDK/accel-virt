#include "icd/opengl/slice_groups.hpp"

#include "core/platform/thread_lock_hold.hpp"
#include "core/trace/function_scope.hpp"

namespace av::glicd {

namespace {
constexpr uint32_t group_shift = 32u;
}

SliceGroups::SliceGroups(BlockSource &memory, ThreadLock &lock)
    : lock_(lock), rows_(memory, Pool::paged), parents_(memory, Pool::paged), members_(memory, Pool::paged),
      pins_(memory, Pool::paged), next_(1u), next_member_(1u), pinning_(0u)
{
    AV_SCOPE("SliceGroups::SliceGroups");
}

ThreadLock &SliceGroups::lock()
{
    AV_SCOPE("SliceGroups::lock");
    return lock_;
}

uint32_t SliceGroups::mint()
{
    AV_SCOPE("SliceGroups::mint");
    const ThreadLockHold hold(lock_);
    return next_++;
}

uint32_t SliceGroups::root_of(uint32_t token) const
{
    AV_SCOPE("SliceGroups::root_of");
    const uint32_t *parent = parents_.find(token);
    for (uint32_t step = 0u; parent != nullptr && step <= parents_.count(); step++) {
        token = *parent;
        parent = parents_.find(token);
    }
    return token;
}

uint32_t SliceGroups::root(uint32_t token) const
{
    AV_SCOPE("SliceGroups::root");
    const ThreadLockHold hold(lock_);
    return root_of(token);
}

uint64_t SliceGroups::key_of(uint32_t group, uint32_t buffer) const
{
    AV_SCOPE("SliceGroups::key_of");
    return (static_cast<uint64_t>(root_of(group)) << group_shift) | buffer;
}

bool SliceGroups::placed_under(uint32_t root) const
{
    AV_SCOPE("SliceGroups::placed_under");
    bool placed = false;
    rows_.for_each([&placed, root](uint64_t key, const Row &) {
        placed = placed || static_cast<uint32_t>(key >> group_shift) == root;
    });
    pins_.for_each([&placed, root](uint64_t key, const Pin &) {
        placed = placed || static_cast<uint32_t>(key >> group_shift) == root;
    });
    return placed;
}

Status SliceGroups::admit_join(uint32_t joiner)
{
    AV_SCOPE("SliceGroups::admit_join");
    const ThreadLockHold hold(lock_);
    if (placed_under(root_of(joiner))) return Status::invalid_state;
    return parents_.reserve(parents_.count() + 1u);
}

Status SliceGroups::join(uint32_t joiner, uint32_t target)
{
    AV_SCOPE("SliceGroups::join");
    const ThreadLockHold hold(lock_);
    const uint32_t       from = root_of(joiner);
    const uint32_t       into = root_of(target);
    if (from == into) return Status::ok;
    if (placed_under(from)) return Status::invalid_state;
    uint32_t slot = 0u;
    return parents_.insert(from, into, slot);
}

bool SliceGroups::same(uint32_t first, uint32_t second) const
{
    AV_SCOPE("SliceGroups::same");
    const ThreadLockHold hold(lock_);
    return root_of(first) == root_of(second);
}

Status SliceGroups::insert(uint32_t group, uint32_t buffer, const Row &row)
{
    AV_SCOPE("SliceGroups::insert");
    if (buffer == 0u || rows_.find(key_of(group, buffer)) != nullptr) return Status::conflict;
    uint32_t slot = 0u;
    return rows_.insert(key_of(group, buffer), row, slot);
}

SliceGroups::Row *SliceGroups::find(uint32_t group, uint32_t buffer)
{
    AV_SCOPE("SliceGroups::find");
    return buffer == 0u ? nullptr : rows_.find(key_of(group, buffer));
}

bool SliceGroups::take(uint32_t group, uint32_t buffer, Row &row)
{
    AV_SCOPE("SliceGroups::take");
    return buffer != 0u && rows_.take(key_of(group, buffer), row);
}

void SliceGroups::drop_owner(const SlicedBuffers *owner)
{
    AV_SCOPE("SliceGroups::drop_owner");
    static_cast<void>(rows_.erase_if([owner](uint64_t, const Row &row) { return row.owner_ == owner; }));
}

Status SliceGroups::enroll(SlicedBuffers *member, uint32_t group, uint64_t &id)
{
    AV_SCOPE("SliceGroups::enroll");
    if (id != 0u && members_.find(id) != nullptr) return Status::ok;
    uint32_t       slot = 0u;
    const uint64_t minted = next_member_;
    const Status   inserted = members_.insert(minted, Member{member, group, minted}, slot);
    if (inserted != Status::ok) return inserted;
    next_member_++;
    id = minted;
    return Status::ok;
}

void SliceGroups::withdraw(uint64_t id)
{
    AV_SCOPE("SliceGroups::withdraw");
    static_cast<void>(members_.erase(id));
}

const SlicedBuffers *SliceGroups::member_of(uint64_t id) const
{
    AV_SCOPE("SliceGroups::member_of");
    const Member *const found = members_.find(id);
    return found != nullptr ? found->member_ : nullptr;
}

const SliceGroups::Member *SliceGroups::next_member(uint32_t group, uint32_t &cursor) const
{
    AV_SCOPE("SliceGroups::next_member");
    const uint32_t root = root_of(group);
    for (uint32_t slot = members_.next_live(cursor); slot != members_.no_slot; slot = members_.next_live(slot + 1u)) {
        const Member *const found = members_.at(slot);
        if (root_of(found->group_) != root) continue;
        cursor = slot + 1u;
        return found;
    }
    cursor = members_.no_slot;
    return nullptr;
}

uint32_t SliceGroups::owned_by(const SlicedBuffers *owner) const
{
    AV_SCOPE("SliceGroups::owned_by");
    uint32_t owned = 0u;
    rows_.for_each([&owned, owner](uint64_t, const Row &row) { owned += row.owner_ == owner ? 1u : 0u; });
    return owned;
}

// Room for one more pin, made before its pages are lent, so a pin the host takes is filed.
Status SliceGroups::spare_pin()
{
    AV_SCOPE("SliceGroups::spare_pin");
    return pins_.reserve(pins_.count() + 1u);
}

// A pin is the group's, as its buffer is (GL 4.6 5.1.3): any context of the group that lets go of the buffer gives the
// pages back, through the context that lent them.
Status SliceGroups::insert_pin(uint32_t group, uint32_t buffer, const Pin &pin)
{
    AV_SCOPE("SliceGroups::insert_pin");
    if (buffer == 0u || pins_.find(key_of(group, buffer)) != nullptr) return Status::conflict;
    uint32_t     slot = 0u;
    const Status inserted = pins_.insert(key_of(group, buffer), pin, slot);
    count_pins();
    return inserted;
}

// Every store call asks whether its buffer is pinned, so a process with no pin answers without the lock.
bool SliceGroups::holds_pins() const
{
    AV_SCOPE("SliceGroups::holds_pins");
    return __atomic_load_n(&pinning_, __ATOMIC_ACQUIRE) != 0u;
}

void SliceGroups::count_pins()
{
    AV_SCOPE("SliceGroups::count_pins");
    __atomic_store_n(&pinning_, pins_.count(), __ATOMIC_RELEASE);
}

bool SliceGroups::pinned(uint32_t group, uint32_t buffer) const
{
    AV_SCOPE("SliceGroups::pinned");
    return buffer != 0u && pins_.find(key_of(group, buffer)) != nullptr;
}

bool SliceGroups::take_pin(uint32_t group, uint32_t buffer, Pin &pin)
{
    AV_SCOPE("SliceGroups::take_pin");
    const bool taken = buffer != 0u && pins_.take(key_of(group, buffer), pin);
    count_pins();
    return taken;
}

void SliceGroups::drop_pins(const PinnedBuffers *owner)
{
    AV_SCOPE("SliceGroups::drop_pins");
    static_cast<void>(pins_.erase_if([owner](uint64_t, const Pin &pin) { return pin.owner_ == owner; }));
    count_pins();
}

uint32_t SliceGroups::pins_of(const PinnedBuffers *owner) const
{
    AV_SCOPE("SliceGroups::pins_of");
    uint32_t pins = 0u;
    pins_.for_each([&pins, owner](uint64_t, const Pin &pin) { pins += pin.owner_ == owner ? 1u : 0u; });
    return pins;
}

uint32_t SliceGroups::count() const
{
    AV_SCOPE("SliceGroups::count");
    return rows_.count();
}

bool SliceGroups::invariants_hold() const
{
    AV_SCOPE("SliceGroups::invariants_hold");
    bool sound = next_ != 0u && next_member_ != 0u;
    rows_.for_each([&sound](uint64_t key, const Row &row) {
        sound = sound && static_cast<uint32_t>(key) != 0u && row.owner_ != nullptr && row.size_ != 0u &&
                row.size_ <= row.slice_.bytes_ && row.map_bytes_ <= row.size_ &&
                row.map_offset_ <= row.size_ - row.map_bytes_ && (row.access_ != 0u || row.map_bytes_ == 0u);
    });
    parents_.for_each([this, &sound](uint32_t token, const uint32_t &parent) {
        sound = sound && token != parent && root_of(parent) != token;
    });
    members_.for_each([this, &sound](uint64_t key, const Member &found) {
        sound = sound && found.member_ != nullptr && key == found.id_ && key < next_member_;
    });
    pins_.for_each([&sound](uint64_t key, const Pin &pin) {
        sound = sound && static_cast<uint32_t>(key) != 0u && pin.owner_ != nullptr && pin.lent_ != nullptr;
    });
    return sound && pinning_ == pins_.count() && rows_.invariants_hold() && parents_.invariants_hold() &&
           members_.invariants_hold() && pins_.invariants_hold();
}

}
