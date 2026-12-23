#ifndef AV_REMOTE_COPY_HPP
#define AV_REMOTE_COPY_HPP

#include "core/support/status.hpp"
#include "device/abi/av_executor.h"
#include "device/threading/main_loop_call.hpp"
#include "proto/renderer/copy_surface_message.hpp"

#include <stddef.h>
#include <stdint.h>

namespace av {

class Host;
class SurfacePair;
struct RemoteCopyProbe;

// The one surface copy the present engine's thread waits for the renderer to make. Only the main loop talks to the
// renderer: the thread leaves the request here, schedules the send on the main loop, and waits up to its time limit.
class RemoteCopy {
public:
    explicit RemoteCopy(Host &host);
    ~RemoteCopy();
    RemoteCopy(const RemoteCopy &) = delete;
    RemoteCopy &operator=(const RemoteCopy &) = delete;

    [[nodiscard]] Status initialize(HostRoutine send, void *context);
    void                 admit();
    void                 refuse();
    void                 abandon();
    [[nodiscard]] bool   copy(const SurfacePair &surfaces, const AvCopyRegion *regions, uint32_t count,
                              uint32_t wait_ms);

    [[nodiscard]] bool take(uint8_t *body, size_t capacity, uint32_t &length);
    void               sent(uint64_t sequence);
    [[nodiscard]] bool answer(uint64_t sequence, bool copied);
    void               fail();

    bool invariants_hold() const;

private:
    enum class Phase : uint8_t { idle, posted, taken, concluded };

    [[nodiscard]] bool post(const CopySurfaceMessage &request);
    [[nodiscard]] bool await(uint64_t deadline);
    void               conclude(bool copied);
    void               tell_unanswered(Phase phase, uint64_t sequence);
    void               release();

    Host              &host_;
    void              *lock_;
    void              *concluded_;
    MainLoopCall       send_call_;
    CopySurfaceMessage request_;
    Phase              phase_;
    bool               admitting_;
    bool               copied_;
    uint64_t           sequence_;
    bool               told_;
    bool               abandoned_;

    friend struct RemoteCopyProbe;
};

}

#endif
