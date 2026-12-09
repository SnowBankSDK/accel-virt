#ifndef AV_CL_LENT_RECORD_HPP
#define AV_CL_LENT_RECORD_HPP

#include "proto/generated/opencl/cl_dispatch_server.h"

#include <stdint.h>

namespace av {

class ClCallbackOwner;

// One record the executor hands the host OpenCL driver as a callback's user data, carrying what the callback gives back
// to its owner. It is lent from the registration until the callback has run, and serves another only then. An owner
// takes what it carries away (0 gives back nothing) while the driver still holds it. The driver may run the callback
// on a thread of its own at any time, even after the owner is gone, so the callback is inside its owner only from
// before it takes what the record carries until it has given it back, and an owner that takes everything away and
// settles each record is never reached again; a callback that finds nothing counts itself late on the record alone.
class ClLentRecord {
public:
    ClLentRecord();

    void                   bind(ClCallbackOwner &owner);
    void                   lend(uint64_t carried);
    [[nodiscard]] uint64_t retire();
    [[nodiscard]] uint64_t take_back();
    void                   settle() const;
    bool                   lent() const;
    uint64_t               carried() const;
    uint64_t               late() const;

    void returned();

    bool invariants_hold() const;

private:
    friend struct ClLentRecordProbe;

    static constexpr uint32_t lent_to_driver = 1u;
    static constexpr uint32_t giving_back = 2u;

    ClCallbackOwner *owner_;
    uint64_t         carried_;
    uint64_t         late_;
    uint32_t         state_;
};

}

extern "C" void CL_CALLBACK av_cl_lent_memory_freed(cl_mem memory, void *user_data);
extern "C" void CL_CALLBACK av_cl_lent_event_reached(cl_event event, cl_int status, void *user_data);

#endif
