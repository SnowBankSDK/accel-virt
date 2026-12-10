#ifndef AV_GL_EXTENSIONS_HPP
#define AV_GL_EXTENSIONS_HPP

#include "proto/generated/opengl/gl_types.h"

#include <stdint.h>

namespace av {

class GlContext;

struct GlExtensionsProbe;

class GlExtensions {
public:
    GlExtensions();

    void configure(GlContext &context);
    bool lists(const char *extension) const;
    uint32_t version() const;

private:
    friend struct GlExtensionsProbe;

    using IntegerQuery = void(APIENTRY *)(GLenum, GLint *);
    using StringQuery = const GLubyte *(APIENTRY *)(GLenum, GLuint);

    IntegerQuery get_integerv_;
    StringQuery  get_stringi_;
};

}

#endif
