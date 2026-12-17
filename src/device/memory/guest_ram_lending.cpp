#include "device/memory/guest_ram_lending.hpp"

#include "core/trace/function_scope.hpp"
#include "device/control/control_request.hpp"
#include "device/host/host.hpp"
#include "proto/wire/wire_reader.hpp"

namespace av {

GuestRamLending::GuestRamLending(BlockSource &blocks, LentPages &pages, uint64_t size, int fd, ContextPlane &plane,
                                 uint64_t key)
    : size_(size), fd_(fd), lock_(nullptr), given_up_(0u), errands_(0u), overlay_(blocks, pages, *this),
      holders_(blocks, Pool::paged)
{
    AV_SCOPE("GuestRamLending::GuestRamLending");
    static_cast<void>(holders_.append(Holder{&plane, key}));
}

GuestRamLending::~GuestRamLending()
{
    AV_SCOPE("GuestRamLending::~GuestRamLending");
}

Status GuestRamLending::initialize(Host &host)
{
    AV_SCOPE("GuestRamLending::initialize");
    return host.create_mutex(lock_);
}

void GuestRamLending::close(Host &host)
{
    AV_SCOPE("GuestRamLending::close");
    host.destroy_mutex(lock_);
    lock_ = nullptr;
}

uint64_t GuestRamLending::size() const
{
    AV_SCOPE("GuestRamLending::size");
    return size_;
}

uint64_t GuestRamLending::start() const
{
    AV_SCOPE("GuestRamLending::start");
    return overlay_.extents() != 0u ? overlay_.extent_address(0u) : 0u;
}

bool GuestRamLending::complete() const
{
    AV_SCOPE("GuestRamLending::complete");
    return errands_ == 0u && overlay_.whole() && overlay_.planned() == size_;
}

Status GuestRamLending::plan(Host &host, ControlRequest &request, size_t offset, uint32_t entries)
{
    AV_SCOPE("GuestRamLending::plan");
    return errands_ == 0u ? overlay_.plan(host, request, offset, entries, size_) : Status::invalid_state;
}

Status GuestRamLending::lay(Host &host)
{
    AV_SCOPE("GuestRamLending::lay");
    host.lock_mutex(lock_);
    const Status laid = overlay_.lay(host, fd_, given_up_);
    host.unlock_mutex(lock_);
    return laid;
}

void GuestRamLending::uncover(Host &host)
{
    AV_SCOPE("GuestRamLending::uncover");
    host.lock_mutex(lock_);
    overlay_.uncover(host);
    host.unlock_mutex(lock_);
}

void GuestRamLending::give_up()
{
    AV_SCOPE("GuestRamLending::give_up");
    __atomic_store_n(&given_up_, 1u, __ATOMIC_RELEASE);
}

bool GuestRamLending::given_up() const
{
    AV_SCOPE("GuestRamLending::given_up");
    return __atomic_load_n(&given_up_, __ATOMIC_ACQUIRE) != 0u;
}

void GuestRamLending::begin_errand()
{
    AV_SCOPE("GuestRamLending::begin_errand");
    errands_++;
}

void GuestRamLending::end_errand()
{
    AV_SCOPE("GuestRamLending::end_errand");
    errands_--;
}

bool GuestRamLending::on_errand() const
{
    AV_SCOPE("GuestRamLending::on_errand");
    return errands_ != 0u;
}

Status GuestRamLending::verify(ControlRequest &request, size_t offset, uint32_t entries, uint32_t &next) const
{
    AV_SCOPE("GuestRamLending::verify");
    constexpr size_t entry_size = GuestPageOverlay::entry_size;
    uint8_t          entry[entry_size] = {};
    if (entries == 0u || request.read(offset + size_t{entries - 1u} * entry_size, entry, sizeof entry) != sizeof entry)
        return Status::invalid_parameter;
    if (entries > overlay_.extents() - next) return Status::invalid_parameter;
    for (uint32_t index = 0u; index < entries; index++) {
        static_cast<void>(request.read(offset + index * entry_size, entry, sizeof entry));
        WireReader     reader(entry, sizeof entry);
        const uint64_t address = reader.read_u64();
        const uint64_t length = reader.read_u32();
        if (address != overlay_.extent_address(next + index) || length != overlay_.extent_length(next + index))
            return Status::invalid_parameter;
    }
    next += entries;
    return Status::ok;
}

Status GuestRamLending::join(ContextPlane &plane, uint64_t key)
{
    AV_SCOPE("GuestRamLending::join");
    return holders_.append(Holder{&plane, key});
}

uint32_t GuestRamLending::leave(const ContextPlane &plane, uint64_t key)
{
    AV_SCOPE("GuestRamLending::leave");
    for (uint32_t index = 0u; index < holders_.size(); index++) {
        if (holders_.at(index).plane_ != &plane || holders_.at(index).key_ != key) continue;
        holders_.remove_swap(index);
        break;
    }
    return holders_.size();
}

bool GuestRamLending::holder_at(uint32_t index, ContextPlane *&plane, uint64_t &key) const
{
    AV_SCOPE("GuestRamLending::holder_at");
    if (index >= holders_.size()) return false;
    plane = holders_.at(index).plane_;
    key = holders_.at(index).key_;
    return true;
}

bool GuestRamLending::held_beyond(const ContextPlane &plane) const
{
    AV_SCOPE("GuestRamLending::held_beyond");
    for (const Holder &holder : holders_)
        if (holder.plane_ != &plane) return true;
    return false;
}

uint32_t GuestRamLending::holders() const
{
    AV_SCOPE("GuestRamLending::holders");
    return holders_.size();
}

void GuestRamLending::give_back(Host &host)
{
    AV_SCOPE("GuestRamLending::give_back");
    give_up();
    host.lock_mutex(lock_);
    overlay_.release(host);
    if (fd_ >= 0) host.close_descriptor(fd_);
    fd_ = -1;
    host.unlock_mutex(lock_);
}

bool GuestRamLending::invariants_hold() const
{
    AV_SCOPE("GuestRamLending::invariants_hold");
    return holders_.invariants_hold() && overlay_.invariants_hold() && overlay_.planned() <= size_ &&
           (holders_.size() == 0u || fd_ >= 0);
}

}
