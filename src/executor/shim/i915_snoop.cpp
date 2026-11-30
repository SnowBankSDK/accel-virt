#include "executor/shim/i915_snoop.hpp"

#include "core/trace/function_scope.hpp"

#include <drm/drm.h>
#include <drm/i915_drm.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace av {

I915Snoop::I915Snoop() : node_(-1), minor_(-1)
{
    AV_SCOPE("I915Snoop::I915Snoop");
}

I915Snoop::~I915Snoop()
{
    AV_SCOPE("I915Snoop::~I915Snoop");
    close_node();
}

Status I915Snoop::snoop(int64_t render_minor, int fd)
{
    AV_SCOPE("I915Snoop::snoop");
    if (fd < 0) return Status::invalid_parameter;
    if (!opened(render_minor)) return Status::not_supported;
    drm_prime_handle prime = {};
    prime.fd = fd;
    if (!control(DRM_IOCTL_PRIME_FD_TO_HANDLE, &prime)) return Status::not_supported;
    drm_i915_gem_caching caching = {};
    caching.handle = prime.handle;
    caching.caching = I915_CACHING_CACHED;
    const bool snooped = control(DRM_IOCTL_I915_GEM_SET_CACHING, &caching);
    drm_gem_close handle = {};
    handle.handle = prime.handle;
    static_cast<void>(control(DRM_IOCTL_GEM_CLOSE, &handle));
    return snooped ? Status::ok : Status::not_supported;
}

bool I915Snoop::opened(int64_t render_minor)
{
    AV_SCOPE("I915Snoop::opened");
    if (node_ >= 0 && minor_ == render_minor) return true;
    close_node();
    if (render_minor < 0) return false;
    char path[32] = {};
    static_cast<void>(snprintf(path, sizeof path, "/dev/dri/renderD%lld", static_cast<long long>(render_minor)));
    node_ = open(path, O_RDWR | O_CLOEXEC);
    if (node_ < 0) return false;
    char        name[driver_name_bytes] = {};
    drm_version version = {};
    version.name = name;
    version.name_len = sizeof name - 1u;
    if (!control(DRM_IOCTL_VERSION, &version) || strcmp(name, "i915") != 0) {
        close_node();
        return false;
    }
    minor_ = render_minor;
    return true;
}

bool I915Snoop::control(unsigned long request, void *argument) const
{
    AV_SCOPE("I915Snoop::control");
    int done = -1;
    do {
        done = ioctl(node_, request, argument);
    } while (done == -1 && (errno == EINTR || errno == EAGAIN));
    return done == 0;
}

void I915Snoop::close_node()
{
    AV_SCOPE("I915Snoop::close_node");
    if (node_ >= 0) static_cast<void>(close(node_));
    node_ = -1;
    minor_ = -1;
}

}
