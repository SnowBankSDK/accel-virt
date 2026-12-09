#include "executor/opencl/cl_source_holds.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/host_memory_source.hpp"
#include "executor/source_memory.hpp"

namespace av {

ClSourceHolds::ClSourceHolds(BlockSource &blocks) : ClCallbackOwner(), holds_(blocks, *this)
{
    AV_SCOPE("ClSourceHolds::ClSourceHolds");
}

cl_int ClSourceHolds::hold(cl_mem buffer, SourceMemory &memory)
{
    AV_SCOPE("ClSourceHolds::hold");
    memory.acquire();
    ClLentRecord *const record = holds_.lend(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&memory)));
    const cl_int        held = record == nullptr ? CL_OUT_OF_HOST_MEMORY
                                                 : ::clSetMemObjectDestructorCallback(buffer, &av_cl_lent_memory_freed, record);
    if (held == CL_SUCCESS) return CL_SUCCESS;
    if (record != nullptr) static_cast<void>(record->take_back());
    memory.owner()->release(memory);
    return held;
}

// Runs on whichever thread the host driver frees the buffer on; the memory's source locks what it touches.
void ClSourceHolds::returned(uint64_t held)
{
    AV_SCOPE("ClSourceHolds::returned");
    SourceMemory *const memory = reinterpret_cast<SourceMemory *>(static_cast<uintptr_t>(held));
    memory->owner()->release(*memory);
}

uint32_t ClSourceHolds::held() const
{
    AV_SCOPE("ClSourceHolds::held");
    return holds_.carrying();
}

bool ClSourceHolds::invariants_hold() const
{
    AV_SCOPE("ClSourceHolds::invariants_hold");
    return holds_.invariants_hold();
}

}
