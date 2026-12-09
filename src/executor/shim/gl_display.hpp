#ifndef AV_GL_DISPLAY_HPP
#define AV_GL_DISPLAY_HPP

#include "executor/shim/gl_texture_modifiers.hpp"

#include <stdint.h>

namespace av {

class GlContextAttributes;
class HostLifecycleGate;

class GlDisplay {
public:

    GlDisplay();
    ~GlDisplay();
    GlDisplay(const GlDisplay &) = delete;
    GlDisplay &operator=(const GlDisplay &) = delete;

    [[nodiscard]] bool open(const uint8_t *uuid, HostLifecycleGate &gate);
    void               close();
    bool               open() const;

    void *create_context(const GlContextAttributes &attributes, void *share) const;
    void *handle() const;
    HostLifecycleGate *lifecycle() const;
    const GlTextureModifiers &texture_modifiers() const;
    [[nodiscard]] bool make_current(void *context) const;
    void  destroy_context(void *context) const;
    void  release_current() const;

private:
    void learn_texture_modifiers();

    void              *display_;
    HostLifecycleGate *gate_;
    GlTextureModifiers textures_;
};

}

#endif
