#ifndef AV_GL_EXTENSIONS_PROBE_HPP
#define AV_GL_EXTENSIONS_PROBE_HPP

#include "executor/shim/gl_extensions.hpp"

#include <stdint.h>

namespace av {

struct GlExtensionsProbe {
    GlExtensionsProbe(GlExtensions &target, int32_t major, int32_t minor, const char *const *names, int32_t count);
    ~GlExtensionsProbe();
    GlExtensionsProbe(const GlExtensionsProbe &) = delete;
    GlExtensionsProbe &operator=(const GlExtensionsProbe &) = delete;

    GlExtensions      &extensions;
    int32_t            major;
    int32_t            minor;
    const char *const *names;
    int32_t            count;
};

}

#endif
