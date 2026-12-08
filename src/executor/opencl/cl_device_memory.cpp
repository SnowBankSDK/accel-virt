#include "executor/opencl/cl_device_memory.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/byte_ledger.hpp"
#include "executor/opencl/cl_freed_memory.hpp"
#include "executor/opencl/cl_image_bytes.hpp"

extern "C" void CL_CALLBACK av_cl_claimed_memory_destroyed(cl_mem, void *user_data)
{
    static_cast<av::ClMemoryClaim *>(user_data)->destroyed();
}

namespace av {

namespace {

constexpr cl_mem_flags host_resident = CL_MEM_USE_HOST_PTR | CL_MEM_ALLOC_HOST_PTR;

uint64_t key_of(const void *address)
{
    AV_SCOPE("key_of");
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(address));
}

}

ClDeviceMemory::ClDeviceMemory(BlockSource &blocks)
    : account_(), host_(), sizes_(blocks, Pool::paged), claims_(), cursor_(0u), freed_(nullptr)
{
    AV_SCOPE("ClDeviceMemory::ClDeviceMemory");
    static_cast<void>(claims_.construct(blocks, Pool::paged));
}

ClDeviceMemory::~ClDeviceMemory()
{
    AV_SCOPE("ClDeviceMemory::~ClDeviceMemory");
    retire_records();
    if (lends()) claims_.forget();
    else claims_.destroy();
}

void ClDeviceMemory::bind(ByteLedger *vram, ByteLedger *host)
{
    AV_SCOPE("ClDeviceMemory::bind");
    account_.bind(vram);
    host_.bind(host);
}

void ClDeviceMemory::share(ClFreedMemory *freed)
{
    AV_SCOPE("ClDeviceMemory::share");
    __atomic_store_n(&freed_, freed, __ATOMIC_RELEASE);
}

// A size from host_bit up cannot be written in a claim, and is more than any budget holds: a bound account refuses it
// as it refuses any take past its room, where it once let it through uncharged.
cl_int ClDeviceMemory::claim(cl_mem_flags flags, uint64_t bytes, uint64_t &claimed)
{
    AV_SCOPE("ClDeviceMemory::claim");
    claimed = 0u;
    if (bytes == 0u) return CL_SUCCESS;
    if ((flags & host_resident) != 0u) {
        if (!host_.bound()) return CL_SUCCESS;
        if (bytes >= host_bit || !host_.take(bytes)) return CL_OUT_OF_HOST_MEMORY;
        claimed = bytes | host_bit;
        return CL_SUCCESS;
    }
    if (!account_.bound()) return CL_SUCCESS;
    if (bytes >= host_bit || !account_.take(bytes)) return CL_MEM_OBJECT_ALLOCATION_FAILURE;
    claimed = bytes;
    return CL_SUCCESS;
}

bool ClDeviceMemory::keep(cl_mem memory, uint64_t claimed)
{
    AV_SCOPE("ClDeviceMemory::keep");
    if (claimed == 0u) return true;
    ClMemoryClaim *const record = lend(claimed);
    if (record == nullptr) {
        unclaim(claimed);
        return false;
    }
    if (::clSetMemObjectDestructorCallback(memory, &av_cl_claimed_memory_destroyed, record) == CL_SUCCESS) return true;
    unclaim(record->take_back());
    return false;
}

// The copy out of a staging buffer may wait on a user event the guest never sets, and the driver keeps the buffer until
// then: uncharged, each queued write would hold device memory past the session's budget.
cl_mem ClDeviceMemory::staged_copy(cl_context context, size_t bytes, const void *source, cl_int &status)
{
    AV_SCOPE("ClDeviceMemory::staged_copy");
    uint64_t claimed = 0u;
    status = claim(CL_MEM_READ_ONLY, bytes, claimed);
    if (status != CL_SUCCESS) return nullptr;
    cl_mem const made =
        ::clCreateBuffer(context, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, bytes, const_cast<void *>(source), &status);
    return staged(made, claimed, status);
}

// An image's bytes are staged in an image of its shape, charged as a staging buffer is, and copied image to image.
cl_mem ClDeviceMemory::staged_image(cl_context context, const cl_image_format &format, const cl_image_desc &desc,
                                    const void *source, cl_int &status)
{
    AV_SCOPE("ClDeviceMemory::staged_image");
    uint64_t claimed = 0u;
    status = claim(CL_MEM_READ_ONLY, ClImageBytes(&format, &desc).bytes(), claimed);
    if (status != CL_SUCCESS) return nullptr;
    cl_mem const made = ::clCreateImage(context, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, &format, &desc,
                                        const_cast<void *>(source), &status);
    return staged(made, claimed, status);
}

cl_mem ClDeviceMemory::staged(cl_mem made, uint64_t claimed, cl_int &status)
{
    AV_SCOPE("ClDeviceMemory::staged");
    if (made == nullptr) {
        unclaim(claimed);
        if (status == CL_SUCCESS) status = CL_OUT_OF_HOST_MEMORY;
        return nullptr;
    }
    status = CL_SUCCESS;
    if (keep(made, claimed)) return made;
    static_cast<void>(::clReleaseMemObject(made));
    status = CL_OUT_OF_HOST_MEMORY;
    return nullptr;
}

ClMemoryClaim *ClDeviceMemory::lend(uint64_t claimed)
{
    AV_SCOPE("ClDeviceMemory::lend");
    KeyedSlots<uint32_t, ClMemoryClaim> &claims = claims_.object();
    const uint32_t                       made = claims.slots();
    uint32_t                             slot = KeyedSlots<uint32_t, ClMemoryClaim>::no_slot;
    for (uint32_t looked = 0u; looked < made && slot == KeyedSlots<uint32_t, ClMemoryClaim>::no_slot; looked++)
        if (!claims.at((cursor_ + looked) % made)->lent()) slot = (cursor_ + looked) % made;
    if (slot == KeyedSlots<uint32_t, ClMemoryClaim>::no_slot) {
        if (claims.insert(made, ClMemoryClaim(), slot) != Status::ok) return nullptr;
        claims.at(slot)->bind(*this);
    }
    cursor_ = slot + 1u;
    ClMemoryClaim *const record = claims.at(slot);
    record->lend(claimed);
    return record;
}

bool ClDeviceMemory::keep_svm(const void *address, uint64_t claimed)
{
    AV_SCOPE("ClDeviceMemory::keep_svm");
    if (claimed == 0u) return true;
    uint64_t *const stale = sizes_.find(key_of(address));
    if (stale != nullptr) {
        unclaim(*stale);
        *stale = claimed;
        return true;
    }
    uint32_t     slot = 0u;
    const Status kept = sizes_.insert(key_of(address), claimed, slot);
    if (kept == Status::ok) return true;
    unclaim(claimed);
    return false;
}

void ClDeviceMemory::unclaim(uint64_t claimed)
{
    AV_SCOPE("ClDeviceMemory::unclaim");
    if ((claimed & host_bit) != 0u) host_.give(claimed & ~host_bit);
    else account_.give(claimed);
}

uint64_t ClDeviceMemory::forget_svm(const void *address)
{
    AV_SCOPE("ClDeviceMemory::forget_svm");
    uint64_t bytes = 0u;
    if (!sizes_.take(key_of(address), bytes)) return 0u;
    unclaim(bytes);
    return bytes & ~host_bit;
}

// Runs on whichever thread the host driver frees the memory on, so it touches only what is atomic.
void ClDeviceMemory::destroyed(uint64_t claimed)
{
    AV_SCOPE("ClDeviceMemory::destroyed");
    unclaim(claimed);
    ClFreedMemory *const freed = __atomic_load_n(&freed_, __ATOMIC_ACQUIRE);
    if (freed != nullptr) static_cast<void>(freed->add_object(claimed & ~host_bit));
}

// From here on a callback gives nothing back through this object, and one that took its claim first has given it back.
void ClDeviceMemory::retire_records()
{
    AV_SCOPE("ClDeviceMemory::retire_records");
    claims_.object().for_each([](uint32_t, ClMemoryClaim &record) {
        static_cast<void>(record.retire());
        record.settle();
    });
}

bool ClDeviceMemory::lends() const
{
    AV_SCOPE("ClDeviceMemory::lends");
    bool lent = false;
    claims_.object().for_each([&lent](uint32_t, const ClMemoryClaim &record) { lent = lent || record.lent(); });
    return lent;
}

uint64_t ClDeviceMemory::clear()
{
    AV_SCOPE("ClDeviceMemory::clear");
    retire_records();
    const uint64_t left = account_.held() + host_.held();
    sizes_.clear();
    static_cast<void>(account_.close());
    static_cast<void>(host_.close());
    return left;
}

// For a session whose host objects are leaked with it: what they hold stays charged, and the callbacks the driver
// may still run for them give back nothing to whoever is made in this object's place, while one already giving back
// has finished before it is.
void ClDeviceMemory::abandon()
{
    AV_SCOPE("ClDeviceMemory::abandon");
    retire_records();
    sizes_.clear();
    static_cast<void>(account_.write_off());
    static_cast<void>(host_.write_off());
}

uint64_t ClDeviceMemory::held() const
{
    AV_SCOPE("ClDeviceMemory::held");
    return account_.held();
}

uint64_t ClDeviceMemory::host_held() const
{
    AV_SCOPE("ClDeviceMemory::host_held");
    return host_.held();
}

uint64_t ClDeviceMemory::cap() const
{
    AV_SCOPE("ClDeviceMemory::cap");
    return account_.cap();
}

uint64_t ClDeviceMemory::advertised() const
{
    AV_SCOPE("ClDeviceMemory::advertised");
    return account_.advertised();
}

bool ClDeviceMemory::bound() const
{
    AV_SCOPE("ClDeviceMemory::bound");
    return account_.bound();
}

uint64_t ClDeviceMemory::free_bytes() const
{
    AV_SCOPE("ClDeviceMemory::free_bytes");
    return account_.admissible();
}

uint32_t ClDeviceMemory::objects() const
{
    AV_SCOPE("ClDeviceMemory::objects");
    uint32_t claimed = 0u;
    claims_.object().for_each([&claimed](uint32_t, const ClMemoryClaim &record) {
        if (record.claimed() != 0u) claimed++;
    });
    return sizes_.count() + claimed;
}

bool ClDeviceMemory::invariants_hold() const
{
    AV_SCOPE("ClDeviceMemory::invariants_hold");
    uint64_t total = 0u;
    uint64_t resident = 0u;
    bool     records = true;
    auto     count = [&total, &resident](uint64_t bytes) {
        if ((bytes & host_bit) != 0u) resident += bytes & ~host_bit;
        else total += bytes;
    };
    sizes_.for_each([&count](uint64_t, const uint64_t &bytes) { count(bytes); });
    claims_.object().for_each([&count, &records](uint32_t, const ClMemoryClaim &record) {
        count(record.claimed());
        records = records && record.invariants_hold();
    });
    return records && total == account_.held() && resident == host_.held() && sizes_.invariants_hold() &&
           claims_.object().invariants_hold();
}

}
