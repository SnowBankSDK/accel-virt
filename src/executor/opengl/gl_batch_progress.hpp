#ifndef AV_GL_BATCH_PROGRESS_HPP
#define AV_GL_BATCH_PROGRESS_HPP

#include "executor/monotonic_clock.hpp"
#include "executor/slice_progress.hpp"
#include "proto/generated/opengl/gl_real_dispatch.h"

#include <stdint.h>

namespace av {

class EventfdWake;
class GlNativeFences;

class GlBatchProgress final : public SliceProgress {
public:
    static constexpr uint32_t most_pending = 32u;

    GlBatchProgress(const glproto::RealGl &gl, const GlNativeFences &natives, EventfdWake &wake);
    GlBatchProgress(const GlBatchProgress &) = delete;
    GlBatchProgress &operator=(const GlBatchProgress &) = delete;

    void owe();
    void fence();
    bool settle();
    void release();
    void forget();

    bool fences() const;

    uint64_t next() const override;
    uint64_t reached() const override;
    uint64_t marked() const;
    bool     pending() const;
    bool     polled() const;
    bool     covers(uint64_t moment) const;

    bool invariants_hold() const;

private:
    struct Pending {
        void    *sync_;
        int      fd_;
        bool     watched_;
        uint64_t mark_;
        uint64_t made_at_;
    };

    bool glsync_fences() const;
    void finished();
    bool signalled(const Pending &row) const;
    void drop(Pending &row);

    const glproto::RealGl &gl_;
    const GlNativeFences  &natives_;
    EventfdWake           &wake_;
    Pending                pending_[most_pending];
    uint32_t               first_;
    uint32_t               count_;
    uint64_t               marked_;
    uint64_t               reached_;
    MonotonicClock         clock_;
    uint64_t               passed_;
    bool                   owed_;
};

}

#endif
