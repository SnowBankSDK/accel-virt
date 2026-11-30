#include "core/support/status.hpp"
#include "executor/shim/i915_snoop.hpp"
#include "harness/framework/test_registry.hpp"

#include <sys/mman.h>
#include <unistd.h>

using av::I915Snoop;
using av::Status;

TEST(i915_snoop, memory_without_a_render_node_is_not_made_snooped)
{ I915Snoop snoop;
  const int fd = memfd_create("i915 snoop", MFD_CLOEXEC);
  CHECK_STATUS(snoop.snoop(-1, fd), Status::not_supported);
  CHECK_STATUS(snoop.snoop(4000, fd), Status::not_supported);
  CHECK_STATUS(snoop.snoop(4000, -1), Status::invalid_parameter);
  ::close(fd); }
