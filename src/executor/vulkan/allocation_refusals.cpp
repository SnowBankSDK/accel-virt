#include "executor/vulkan/allocation_refusals.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

AllocationRefusals::AllocationRefusals() : types_(), codes_(), cadences_(), known_(0u), others_()
{
    AV_SCOPE("AllocationRefusals::AllocationRefusals");
}

bool AllocationRefusals::hear(uint32_t host_type, int32_t code, uint64_t &seen)
{
    AV_SCOPE("AllocationRefusals::hear");
    LogCadence &cadence = cadence_of(host_type, code);
    const bool  speaks = cadence.speaks();
    seen = cadence.seen();
    return speaks;
}

LogCadence &AllocationRefusals::cadence_of(uint32_t host_type, int32_t code)
{
    AV_SCOPE("AllocationRefusals::cadence_of");
    for (uint32_t kind = 0u; kind < known_; kind++)
        if (types_[kind] == host_type && codes_[kind] == code) return cadences_[kind];
    // A guest can only name a few host types and the driver answers a few codes; past the table every
    // further kind shares one count, so the host is probed at most once more however many kinds appear.
    if (known_ == kinds) return others_;
    types_[known_] = host_type;
    codes_[known_] = code;
    return cadences_[known_++];
}

}
