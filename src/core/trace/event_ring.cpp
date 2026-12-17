#include "core/trace/event_ring.hpp"

#include "core/trace/event_ring_layout.hpp"
#include "core/trace/event_storage.hpp"

namespace av {

namespace {

constexpr uint32_t begin_bit = 0x80000000u;
constexpr size_t   room_at = 8u;

void put32(uint8_t *at, uint32_t value)
{
    __builtin_memcpy(at, &value, sizeof value);
}

void put64(uint8_t *at, uint64_t value)
{
    __builtin_memcpy(at, &value, sizeof value);
}

}

EventRing::EventRing() : region_(nullptr), slots_(0u), events_per_slot_(0u), storage_(nullptr), events_at_once_(0u) {}

Status EventRing::initialize(uint8_t *region, size_t bytes, uint32_t slots, uint32_t events_per_slot)
{
    if (region == nullptr || slots == 0u || events_per_slot == 0u || bytes < EventRingLayout(slots, events_per_slot).bytes())
        return Status::invalid_parameter;
    put32(region, magic);
    put32(region + 4u, version);
    put32(region + 8u, slots);
    put32(region + 12u, events_per_slot);
    region_ = region;
    slots_ = slots;
    events_per_slot_ = events_per_slot;
    return Status::ok;
}

Status EventRing::grow_from(EventStorage &storage, uint32_t events_at_once)
{
    if (region_ == nullptr || events_at_once == 0u) return Status::invalid_parameter;
    for (uint32_t slot = 0u; slot < slots_; slot++) {
        const Status reserved = storage.reserve(slot_at(slot), slot_header_bytes);
        if (reserved != Status::ok) return reserved;
    }
    storage_ = &storage;
    events_at_once_ = events_at_once;
    return Status::ok;
}

void EventRing::describe_clock(uint64_t ticks_per_second)
{
    if (region_ != nullptr) put64(region_ + 16u, ticks_per_second);
}

bool EventRing::recording() const
{
    return region_ != nullptr;
}

void EventRing::record(uint32_t slot, uint64_t time, uint64_t name, uint32_t thread, bool begin)
{
    if (region_ == nullptr || slot >= slots_) return;
    const uint64_t stop = __atomic_load_n(reinterpret_cast<const uint64_t *>(region_ + 24u), __ATOMIC_RELAXED);
    if (stop != 0u && time >= stop) return;
    uint8_t *const base = region_ + slot_at(slot);
    uint64_t written = 0u;
    __builtin_memcpy(&written, base, sizeof written);
    const uint64_t kept = storage_ != nullptr ? room(slot, written) : events_per_slot_;
    if (kept == 0u) return;
    uint8_t *const event = base + slot_header_bytes + (written % kept) * event_bytes;
    put64(event, time);
    put64(event + 8u, name);
    put32(event + 16u, (thread & ~begin_bit) | (begin ? begin_bit : 0u));
    put32(event + 20u, 0u);
    __atomic_store_n(reinterpret_cast<uint64_t *>(base), written + 1u, __ATOMIC_RELEASE);
}

size_t EventRing::slot_at(uint32_t slot) const
{
    return header_bytes + static_cast<size_t>(slot) * (slot_header_bytes + static_cast<size_t>(events_per_slot_) * event_bytes);
}

// A slot grows only while it is exactly full, so once its storage is refused it wraps at the room it has for good.
uint64_t EventRing::room(uint32_t slot, uint64_t written)
{
    uint8_t *const base = region_ + slot_at(slot);
    uint64_t       room = 0u;
    __builtin_memcpy(&room, base + room_at, sizeof room);
    if (written != room || room == events_per_slot_) return room;
    const uint64_t left = events_per_slot_ - room;
    const uint64_t more = left < events_at_once_ ? left : events_at_once_;
    const size_t   end = slot_at(slot) + slot_header_bytes + static_cast<size_t>(room) * event_bytes;
    if (storage_->reserve(end, static_cast<size_t>(more) * event_bytes) != Status::ok) return room;
    put64(base + room_at, room + more);
    return room + more;
}

}
