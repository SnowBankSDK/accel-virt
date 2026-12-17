#include "device/memory/guest_ram_lendings.hpp"

#include "core/trace/function_scope.hpp"
#include "device/host/host.hpp"

namespace av {

GuestRamLendings::GuestRamLendings(BlockSource &blocks) : pages_(blocks), lendings_(blocks), blocks_(blocks)
{
    AV_SCOPE("GuestRamLendings::GuestRamLendings");
}

GuestRamLending *GuestRamLendings::lend(Host &host, uint64_t size, int fd, ContextPlane &plane, uint64_t key)
{
    AV_SCOPE("GuestRamLendings::lend");
    GuestRamLending *made = nullptr;
    Status           status = lendings_.create(made, blocks_, pages_, size, fd, plane, key);
    if (status == Status::ok) {
        status = made->initialize(host);
        if (status == Status::ok) return made;
        static_cast<void>(lendings_.destroy(made));
    }
    host.close_descriptor(fd);
    return nullptr;
}

// Another device may be giving these very pages back on its own thread: they are finished with here, so that the caller
// can lend them anew.
GuestRamLending *GuestRamLendings::join(Host &host, uint64_t first_address, uint64_t size, ContextPlane &plane,
                                        uint64_t key)
{
    AV_SCOPE("GuestRamLendings::join");
    GuestRamLending *const found = pages_.owner_of(first_address);
    if (found != nullptr && found->given_up()) {
        found->give_back(host);
        return nullptr;
    }
    if (found == nullptr || found->start() != first_address || found->size() != size || !found->complete() ||
        !found->held_beyond(plane) || found->join(plane, key) != Status::ok)
        return nullptr;
    return found;
}

void GuestRamLendings::leave(Host &host, GuestRamLending &lending, const ContextPlane &plane, uint64_t key)
{
    AV_SCOPE("GuestRamLendings::leave");
    if (lending.leave(plane, key) != 0u) return;
    lending.give_back(host);
    if (!lending.on_errand()) end(host, lending);
}

// The errand's thread may still be about to use a lending every holder has left, so its errand ends it then.
void GuestRamLendings::errand_over(Host &host, GuestRamLending &lending)
{
    AV_SCOPE("GuestRamLendings::errand_over");
    lending.end_errand();
    if (lending.holders() == 0u && !lending.on_errand()) end(host, lending);
}

void GuestRamLendings::end(Host &host, GuestRamLending &lending)
{
    AV_SCOPE("GuestRamLendings::end");
    lending.close(host);
    static_cast<void>(lendings_.destroy(&lending));
}

uint32_t GuestRamLendings::live() const
{
    AV_SCOPE("GuestRamLendings::live");
    return lendings_.live();
}

uint64_t GuestRamLendings::pages() const
{
    AV_SCOPE("GuestRamLendings::pages");
    return pages_.count();
}

bool GuestRamLendings::invariants_hold() const
{
    AV_SCOPE("GuestRamLendings::invariants_hold");
    bool held = pages_.invariants_hold() && lendings_.invariants_hold();
    lendings_.for_each([&held](const GuestRamLending &lending) { held = held && lending.invariants_hold(); });
    return held;
}

}
