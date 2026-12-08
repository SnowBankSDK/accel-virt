#ifndef AV_GL_FENCE_LOANS_HPP
#define AV_GL_FENCE_LOANS_HPP

#include "proto/generated/opengl/gl_real_dispatch.h"

#include <stdint.h>

namespace av {

class GlSharedFences;

// The sibling syncs one context borrowed for the command it is running, given back once the command has run.
class GlFenceLoans {
public:
    static constexpr uint32_t most_loans = 4u;

    explicit GlFenceLoans(const glproto::RealGl &gl);
    GlFenceLoans(const GlFenceLoans &) = delete;
    GlFenceLoans &operator=(const GlFenceLoans &) = delete;

    void  join(GlSharedFences *shared);
    void *borrow(uint64_t token, uint64_t nanoseconds);
    void  settle();

    uint32_t count() const;
    bool     invariants_hold() const;

private:
    const glproto::RealGl &gl_;
    GlSharedFences        *shared_;
    void                  *loans_[most_loans];
    uint32_t               count_;
};

}

#endif
