#ifndef AV_POSIX_RENDERER_DESCRIPTOR_HPP
#define AV_POSIX_RENDERER_DESCRIPTOR_HPP

#include "core/support/file_identity.hpp"

namespace av {

class PosixRendererDescriptor {
public:
    explicit PosixRendererDescriptor(int descriptor);

    FileIdentity identity() const;

private:
    int descriptor_;
};

}

#endif
