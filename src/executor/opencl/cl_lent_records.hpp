#ifndef AV_CL_LENT_RECORDS_HPP
#define AV_CL_LENT_RECORDS_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/object_storage.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/opencl/cl_lent_record.hpp"

#include <stdint.h>

namespace av {

class BlockSource;
class ClCallbackOwner;

// The records an owner lends the host OpenCL driver for later callbacks, bound to that owner. Its end takes away what
// every record carries, waits out a callback already giving back, and keeps for good the records the driver still
// holds, so a late callback finds its record and reaches nothing of the owner. An owner declares these last, so they
// end first, while the rest of the owner is whole for a callback that is still giving back.
class ClLentRecords {
public:
    ClLentRecords(BlockSource &blocks, ClCallbackOwner &owner);
    ~ClLentRecords();
    ClLentRecords(const ClLentRecords &) = delete;
    ClLentRecords &operator=(const ClLentRecords &) = delete;

    ClLentRecord *lend(uint64_t carried);
    uint32_t      retire();

    template <typename Visitor>
    void for_each(Visitor visit) const;

    uint32_t carrying() const;
    uint32_t made() const;
    uint64_t late() const;
    bool     lends() const;

    bool invariants_hold() const;

private:
    friend struct ClLentRecordsProbe;

    ObjectStorage<KeyedSlots<uint32_t, ClLentRecord>> slots_;
    ClCallbackOwner                                  &owner_;
    uint32_t                                          cursor_;
};

template <typename Visitor>
void ClLentRecords::for_each(Visitor visit) const
{
    AV_SCOPE("ClLentRecords::for_each");
    slots_.object().for_each([&visit](uint32_t, const ClLentRecord &record) { visit(record); });
}

}

#endif
