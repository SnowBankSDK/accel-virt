#include "executor/opengl/gl_buffer_bindings.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

struct TargetBinding {
    uint32_t target_;
    uint32_t binding_;
};

// Every buffer target of GL 4.6 and the state its bound buffer is read back from. GL_TEXTURE_BUFFER is read back
// through its own enum (GL_TEXTURE_BUFFER_BINDING), not GL_TEXTURE_BUFFER_DATA_STORE_BINDING, which is a texture level's.
constexpr TargetBinding bindings[] = {
    {0x8892u, 0x8894u}, {0x8893u, 0x8895u}, {0x88EBu, 0x88EDu}, {0x88ECu, 0x88EFu}, {0x8A11u, 0x8A28u},
    {0x8C2Au, 0x8C2Au}, {0x8C8Eu, 0x8C8Fu}, {0x8F36u, 0x8F36u}, {0x8F37u, 0x8F37u}, {0x8F3Fu, 0x8F43u},
    {0x90D2u, 0x90D3u}, {0x90EEu, 0x90EFu}, {0x9192u, 0x9193u}, {0x92C0u, 0x92C1u}, {0x80EEu, 0x80EFu},
};

}

GlBufferBindings::GlBufferBindings(const glproto::RealGl &gl) : gl_(gl)
{
    AV_SCOPE("GlBufferBindings::GlBufferBindings");
}

bool GlBufferBindings::bound(uint32_t target, uint32_t &buffer) const
{
    AV_SCOPE("GlBufferBindings::bound");
    buffer = 0u;
    for (const TargetBinding &row : bindings) {
        if (row.target_ != target) continue;
        GLint name = 0;
        if (gl_.glGetIntegerv != nullptr) gl_.glGetIntegerv(row.binding_, &name);
        buffer = name > 0 ? static_cast<uint32_t>(name) : 0u;
        return true;
    }
    return false;
}

}
