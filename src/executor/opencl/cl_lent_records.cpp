#include "executor/opencl/cl_lent_records.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

ClLentRecords::ClLentRecords(BlockSource &blocks, ClCallbackOwner &owner) : slots_(), owner_(owner), cursor_(0u)
{
    AV_SCOPE("ClLentRecords::ClLentRecords");
    static_cast<void>(slots_.construct(blocks, Pool::paged));
}

ClLentRecords::~ClLentRecords()
{
    AV_SCOPE("ClLentRecords::~ClLentRecords");
    static_cast<void>(retire());
    if (lends()) slots_.forget();
    else slots_.destroy();
}

ClLentRecord *ClLentRecords::lend(uint64_t carried)
{
    AV_SCOPE("ClLentRecords::lend");
    KeyedSlots<uint32_t, ClLentRecord> &slots = slots_.object();
    const uint32_t                      made = slots.slots();
    uint32_t                            slot = KeyedSlots<uint32_t, ClLentRecord>::no_slot;
    for (uint32_t looked = 0u; looked < made && slot == KeyedSlots<uint32_t, ClLentRecord>::no_slot; looked++)
        if (!slots.at((cursor_ + looked) % made)->lent()) slot = (cursor_ + looked) % made;
    if (slot == KeyedSlots<uint32_t, ClLentRecord>::no_slot) {
        if (slots.insert(made, ClLentRecord(), slot) != Status::ok) return nullptr;
        slots.at(slot)->bind(owner_);
    }
    cursor_ = slot + 1u;
    ClLentRecord *const record = slots.at(slot);
    record->lend(carried);
    return record;
}

// From here on a callback gives nothing back through the owner, and one that took what its record carried first has
// given it back. The count is of the records whose carrying this took away.
uint32_t ClLentRecords::retire()
{
    AV_SCOPE("ClLentRecords::retire");
    uint32_t retired = 0u;
    slots_.object().for_each([&retired](uint32_t, ClLentRecord &record) {
        if (record.retire() != 0u) retired++;
        record.settle();
    });
    return retired;
}

uint32_t ClLentRecords::carrying() const
{
    AV_SCOPE("ClLentRecords::carrying");
    uint32_t carrying = 0u;
    for_each([&carrying](const ClLentRecord &record) {
        if (record.carried() != 0u) carrying++;
    });
    return carrying;
}

uint32_t ClLentRecords::made() const
{
    AV_SCOPE("ClLentRecords::made");
    return slots_.object().slots();
}

uint64_t ClLentRecords::late() const
{
    AV_SCOPE("ClLentRecords::late");
    uint64_t late = 0u;
    for_each([&late](const ClLentRecord &record) { late += record.late(); });
    return late;
}

bool ClLentRecords::lends() const
{
    AV_SCOPE("ClLentRecords::lends");
    bool lent = false;
    for_each([&lent](const ClLentRecord &record) { lent = lent || record.lent(); });
    return lent;
}

bool ClLentRecords::invariants_hold() const
{
    AV_SCOPE("ClLentRecords::invariants_hold");
    bool records = true;
    for_each([&records](const ClLentRecord &record) { records = records && record.invariants_hold(); });
    return records && slots_.object().invariants_hold();
}

}
