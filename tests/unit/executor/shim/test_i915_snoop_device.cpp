#include "core/support/status.hpp"
#include "executor/shim/i915_snoop.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <drm/drm.h>
#include <drm/i915_drm.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

using av::I915Snoop;
using av::Status;

namespace {

constexpr int first_render_minor = 128;
constexpr int render_minors = 64;

int open_render(int minor)
{
    char path[32] = {};
    snprintf(path, sizeof path, "/dev/dri/renderD%d", minor);
    return open(path, O_RDWR | O_CLOEXEC);
}

bool is_i915(int node)
{
    char        name[8] = {};
    drm_version version = {};
    version.name = name;
    version.name_len = sizeof name - 1u;
    return ioctl(node, DRM_IOCTL_VERSION, &version) == 0 && strcmp(name, "i915") == 0;
}

}

TEST(i915_snoop_device, an_i915_object_becomes_snooped_and_another_driver_s_node_is_not_used)
{ for (int minor = first_render_minor; minor < first_render_minor + render_minors; minor++) {
      const int node = open_render(minor);
      if (node < 0) continue;
      I915Snoop snoop;
      if (!is_i915(node)) {
          const int fd = memfd_create("not i915", MFD_CLOEXEC);
          CHECK_STATUS(snoop.snoop(minor, fd), Status::not_supported);
          close(fd);
          close(node);
          continue;
      }
      drm_i915_gem_create created = {};
      created.size = 0x10000u;
      CHECK_EQ(ioctl(node, DRM_IOCTL_I915_GEM_CREATE, &created), 0);
      drm_prime_handle exported = {};
      exported.handle = created.handle;
      exported.flags = DRM_CLOEXEC | DRM_RDWR;
      CHECK_EQ(ioctl(node, DRM_IOCTL_PRIME_HANDLE_TO_FD, &exported), 0);
      drm_i915_gem_caching caching = {};
      caching.handle = created.handle;
      caching.caching = I915_CACHING_NONE;
      CHECK_EQ(ioctl(node, DRM_IOCTL_I915_GEM_SET_CACHING, &caching), 0);
      CHECK_STATUS(snoop.snoop(minor, exported.fd), Status::ok);
      caching.caching = I915_CACHING_NONE;
      CHECK_EQ(ioctl(node, DRM_IOCTL_I915_GEM_GET_CACHING, &caching), 0);
      CHECK_EQ(caching.caching, std::uint32_t{I915_CACHING_CACHED});
      CHECK_STATUS(snoop.snoop(minor, exported.fd), Status::ok);
      drm_gem_close handle = {};
      handle.handle = created.handle;
      ioctl(node, DRM_IOCTL_GEM_CLOSE, &handle);
      close(exported.fd);
      close(node);
  } }
