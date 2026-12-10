#ifndef AV_GL_LEVEL_READ_HPP
#define AV_GL_LEVEL_READ_HPP

#include <stdint.h>

namespace av {

class DriverLog;
class GlExtensions;

class GlLevelRead {
public:
    GlLevelRead();

    void        choose(const GlExtensions &extensions);
    const char *name() const;
    void        report(DriverLog &lines) const;

private:
    const char *name_;
    uint32_t    version_;
};

}

#endif
