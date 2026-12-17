#include "device/memory/guest_page_overlay.hpp"

#include "core/trace/function_scope.hpp"
#include "device/control/control_request.hpp"
#include "device/host/host.hpp"
#include "device/memory/lent_pages.hpp"
#include "proto/wire/wire_reader.hpp"

namespace av {

namespace {

constexpr const char *unrestored = "virtio-gpu-av: a lent guest run could not be given its RAM back";

}

GuestPageOverlay::GuestPageOverlay(BlockSource &blocks, LentPages &lent, GuestRamLending &owner)
    : lent_(lent), owner_(owner), runs_(blocks, Pool::paged), extents_(blocks, Pool::paged), planned_(0u),
      laid_(0u)
{
    AV_SCOPE("GuestPageOverlay::GuestPageOverlay");
}

GuestPageOverlay::~GuestPageOverlay()
{
    AV_SCOPE("GuestPageOverlay::~GuestPageOverlay");
}

Status GuestPageOverlay::plan(Host &host, ControlRequest &request, size_t offset, uint32_t entries, uint64_t size)
{
    AV_SCOPE("GuestPageOverlay::plan");
    host.require_main_loop("GuestPageOverlay::plan");
    uint8_t entry[entry_size] = {};
    if (entries == 0u || request.read(offset + size_t{entries - 1u} * entry_size, entry, sizeof entry) != sizeof entry)
        return Status::invalid_parameter;
    for (uint32_t index = 0u; index < entries; index++) {
        static_cast<void>(request.read(offset + index * entry_size, entry, sizeof entry));
        WireReader     reader(entry, sizeof entry);
        const uint64_t address = reader.read_u64();
        const uint64_t length = reader.read_u32();
        const Status   planned = plan_entry(host, address, length, size);
        if (planned != Status::ok) return planned;
    }
    return Status::ok;
}

Status GuestPageOverlay::plan_entry(Host &host, uint64_t address, uint64_t length, uint64_t size)
{
    AV_SCOPE("GuestPageOverlay::plan_entry");
    if (length == 0u || address + length < address || address % page_size != 0u || length % page_size != 0u ||
        length > size - planned_)
        return Status::invalid_parameter;
    if (extents_.reserve(extents_.size() + 1u) != Status::ok) return Status::no_memory;
    const Status claimed = lent_.claim(address, length, owner_);
    if (claimed != Status::ok) return claimed;
    const uint64_t first = address;
    const uint64_t whole = length;
    while (length != 0u) {
        uint64_t    mapped = length;
        bool        direct = false;
        void *const pointer = host.map_guest(address, mapped, direct);
        Status      status = pointer == nullptr || mapped == 0u ? Status::not_found : Status::ok;
        if (status == Status::ok) status = direct ? plan_run(pointer, mapped, address) : Status::not_supported;
        if (status != Status::ok) {
            if (pointer != nullptr) host.unmap_guest(pointer, mapped);
            lent_.release(address, length);
            return status;
        }
        address += mapped;
        length -= mapped;
    }
    static_cast<void>(extents_.append(Extent{first, whole}));
    return Status::ok;
}

Status GuestPageOverlay::plan_run(void *pointer, uint64_t length, uint64_t address)
{
    AV_SCOPE("GuestPageOverlay::plan_run");
    const Status appended = runs_.append(Run{pointer, length, address, planned_});
    if (appended == Status::ok) planned_ += length;
    return appended;
}

// Every run costs a few mappings and makes KVM drop the page it held, and the guest's pages are scattered: 16 MiB took
// over 100 ms. Only lay() and uncover() do that, so that a thread other than the main loop can.
Status GuestPageOverlay::lay(Host &host, int fd, const uint32_t &given_up)
{
    AV_SCOPE("GuestPageOverlay::lay");
    for (; laid_ < runs_.size(); laid_++) {
        if (__atomic_load_n(&given_up, __ATOMIC_ACQUIRE) != 0u) return Status::invalid_state;
        const Run   &run = runs_.at(laid_);
        const Status overlaid = host.overlay_guest_run(run.pointer_, run.length_, fd, run.offset_);
        if (overlaid != Status::ok) return overlaid;
    }
    return Status::ok;
}

void GuestPageOverlay::uncover(Host &host)
{
    AV_SCOPE("GuestPageOverlay::uncover");
    for (; laid_ != 0u; laid_--) {
        const Run &run = runs_.at(laid_ - 1u);
        if (host.restore_guest_run(run.pointer_, run.length_) != Status::ok) host.log(unrestored);
    }
}

void GuestPageOverlay::release(Host &host)
{
    AV_SCOPE("GuestPageOverlay::release");
    host.require_main_loop("GuestPageOverlay::release");
    uncover(host);
    for (const Run &run : runs_) {
        host.unmap_guest(run.pointer_, run.length_);
        lent_.release(run.address_, run.length_);
    }
    runs_.clear();
    extents_.clear();
    planned_ = 0u;
}

uint64_t GuestPageOverlay::planned() const
{
    AV_SCOPE("GuestPageOverlay::planned");
    return planned_;
}

bool GuestPageOverlay::whole() const
{
    AV_SCOPE("GuestPageOverlay::whole");
    return laid_ == runs_.size();
}

uint32_t GuestPageOverlay::runs() const
{
    AV_SCOPE("GuestPageOverlay::runs");
    return runs_.size();
}

uint32_t GuestPageOverlay::extents() const
{
    AV_SCOPE("GuestPageOverlay::extents");
    return extents_.size();
}

uint64_t GuestPageOverlay::extent_address(uint32_t index) const
{
    AV_SCOPE("GuestPageOverlay::extent_address");
    return extents_.at(index).address_;
}

uint64_t GuestPageOverlay::extent_length(uint32_t index) const
{
    AV_SCOPE("GuestPageOverlay::extent_length");
    return extents_.at(index).length_;
}

bool GuestPageOverlay::invariants_hold() const
{
    AV_SCOPE("GuestPageOverlay::invariants_hold");
    uint64_t sum = 0u;
    for (const Run &run : runs_) {
        sum += run.length_;
        if (!lent_.lent(run.address_)) return false;
    }
    return runs_.invariants_hold() && extents_.invariants_hold() && sum == planned_ &&
           laid_ <= runs_.size();
}

}
