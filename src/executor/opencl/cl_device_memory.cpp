#include "executor/opencl/cl_device_memory.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/byte_ledger.hpp"
#include "executor/opencl/cl_freed_memory.hpp"
#include "executor/opencl/cl_image_bytes.hpp"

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
    : ClCallbackOwner(), account_(), host_(), sizes_(blocks, Pool::paged), freed_(nullptr), claims_(blocks, *this)
{
    AV_SCOPE("ClDeviceMemory::ClDeviceMemory");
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
    ClLentRecord *const record = claims_.lend(claimed);
    if (record == nullptr) {
        unclaim(claimed);
        return false;
    }
    if (::clSetMemObjectDestructorCallback(memory, &av_cl_lent_memory_freed, record) == CL_SUCCESS) return true;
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
void ClDeviceMemory::returned(uint64_t claimed)
{
    AV_SCOPE("ClDeviceMemory::returned");
    unclaim(claimed);
    ClFreedMemory *const freed = __atomic_load_n(&freed_, __ATOMIC_ACQUIRE);
    if (freed != nullptr) static_cast<void>(freed->add_object(claimed & ~host_bit));
}

uint64_t ClDeviceMemory::clear()
{
    AV_SCOPE("ClDeviceMemory::clear");
    static_cast<void>(claims_.retire());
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
    static_cast<void>(claims_.retire());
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
    return sizes_.count() + claims_.carrying();
}

bool ClDeviceMemory::invariants_hold() const
{
    AV_SCOPE("ClDeviceMemory::invariants_hold");
    uint64_t total = 0u;
    uint64_t resident = 0u;
    auto     count = [&total, &resident](uint64_t bytes) {
        if ((bytes & host_bit) != 0u) resident += bytes & ~host_bit;
        else total += bytes;
    };
    sizes_.for_each([&count](uint64_t, const uint64_t &bytes) { count(bytes); });
    claims_.for_each([&count](const ClLentRecord &record) { count(record.carried()); });
    return total == account_.held() && resident == host_.held() && sizes_.invariants_hold() &&
           claims_.invariants_hold();
}

}
