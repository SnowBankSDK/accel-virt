#ifndef AV_CL_EVENT_SIGNALS_HPP
#define AV_CL_EVENT_SIGNALS_HPP

#include "executor/opencl/cl_callback_owner.hpp"
#include "executor/opencl/cl_lent_records.hpp"
#include "executor/wake_signal.hpp"
#include "proto/generated/opencl/cl_dispatch_server.h"

#include <stdint.h>

namespace av {

struct ClEventSignalsProbe;

// The clSetEventCallback registrations the executor made to wake the session: each rides a ClLentRecord carrying the
// generation of the session it signals, which a session that ends takes away while the host still holds it.
class ClEventSignals final : public ClCallbackOwner {
public:
    explicit ClEventSignals(BlockSource &blocks);
    ClEventSignals(const ClEventSignals &) = delete;
    ClEventSignals &operator=(const ClEventSignals &) = delete;

    void bind(void (*signal)(void *context), void *context);
    bool bound() const;

    ClLentRecord        *take();
    void                 give_back(ClLentRecord *registration);
    [[nodiscard]] cl_int watch(cl_event event, cl_int type);
    void                 returned(uint64_t generation) override;

    void answered();

    void shut_down();

    uint32_t outstanding() const;
    uint64_t signalled() const;
    uint64_t stale() const;

    bool invariants_hold() const;

    void signal_from_host(uint64_t generation);

private:
    friend struct ClEventSignalsProbe;

    uint64_t      generation_;
    uint32_t      taken_;
    uint64_t      signalled_;
    uint64_t      stale_;
    WakeSignal    wake_;
    ClLentRecords registrations_;
};

}

#endif
