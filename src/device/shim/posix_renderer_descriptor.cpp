#include "device/shim/posix_renderer_descriptor.hpp"

#include "core/trace/function_scope.hpp"

#include <stdint.h>
#include <sys/stat.h>

namespace av {

PosixRendererDescriptor::PosixRendererDescriptor(int descriptor) : descriptor_(descriptor)
{
    AV_SCOPE("PosixRendererDescriptor::PosixRendererDescriptor");
}

FileIdentity PosixRendererDescriptor::identity() const
{
    AV_SCOPE("PosixRendererDescriptor::identity");
    struct stat found = {};
    if (descriptor_ < 0 || fstat(descriptor_, &found) != 0) return FileIdentity();
    return FileIdentity(static_cast<uint64_t>(found.st_dev), static_cast<uint64_t>(found.st_ino));
}

}
