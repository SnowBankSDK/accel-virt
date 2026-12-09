#ifndef AV_GL_BUFFER_BINDINGS_HPP
#define AV_GL_BUFFER_BINDINGS_HPP

#include "core/support/keyed_slots.hpp"
#include "proto/generated/opengl/gl_real_dispatch.h"

#include <stdint.h>

namespace av {

class BlockSource;
class GlStoreBook;

// The buffer each target of one context binds, kept from the binds the context decodes: a call made through a target
// is judged without asking the driver, since a glGet waits for a threaded driver to drain its queue. Only a bind the GL
// cannot refuse is kept, since a refused bind leaves the old binding (GL 4.6 2.3.1): one of zero or of a buffer the share
// group holds a store for, or of a vertex array seen bound. Any other bind, an indexed one (whose index, range and
// alignment the GL judges) or a call the executor does not follow has the binding asked once more.
class GlBufferBindings {
public:
    static constexpr uint32_t targets = 15u;

    GlBufferBindings(BlockSource &blocks, glproto::RealGl &gl, GlStoreBook &stores);
    GlBufferBindings(const GlBufferBindings &) = delete;
    GlBufferBindings &operator=(const GlBufferBindings &) = delete;

    void install();
    void restart();

    [[nodiscard]] bool bound(uint32_t target, uint32_t &buffer);
    void               bind(uint32_t target, uint32_t buffer);
    void               bind_vertex_array(uint32_t array);
    void               attach_elements(uint32_t array, uint32_t buffer);
    void               forget_buffers(int32_t count, const uint32_t *buffers);
    void               forget_vertex_arrays(int32_t count, const uint32_t *arrays);
    void               unlearn(uint32_t target);

    bool invariants_hold() const;

private:
    static constexpr uint32_t unknown = 0xFFFFFFFFu;

    bool     certain(uint32_t buffer);
    uint32_t asked(uint32_t binding);
    uint32_t vertex_array();
    void     keep_elements(uint32_t array, uint32_t buffer);

    glproto::RealGl               &gl_;
    GlStoreBook                   &stores_;
    uint32_t                       buffers_[targets];
    uint32_t                       vertex_array_;
    KeyedSlots<uint32_t, uint32_t> elements_;
};

}

#endif
