#ifndef AV_GLICD_GL_ERROR_QUERY_HPP
#define AV_GLICD_GL_ERROR_QUERY_HPP

#include <stdint.h>

namespace av {
class ClientTransport;
}

namespace av::glicd {

// The host answers glGetError with the counts of the context's errors (GlErrorWord), the same counts the arena
// publishes; a call that cannot be asked answers 0, which counts nothing.
class GlErrorQuery {
public:
    explicit GlErrorQuery(ClientTransport &transport);

    uint64_t ask();

private:
    ClientTransport &transport_;
};

}

#endif
