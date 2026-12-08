#include "executor/shim/gl_extensions.hpp"
#include "harness/executor/gl_extensions_probe.hpp"
#include "harness/framework/test_registry.hpp"

using av::GlExtensions;
using av::GlExtensionsProbe;

namespace {

constexpr const char *listed[] = {"GL_ARB_robustness", "GL_KHR_debug"};

}

TEST(gl_extensions, lists_nothing_until_it_has_a_context_to_ask)
{ GlExtensions extensions;
  CHECK(!extensions.lists("GL_EXT_memory_object")); }

TEST(gl_extensions, has_no_version_until_it_has_a_context_to_ask)
{ GlExtensions extensions;
  CHECK_EQ(extensions.version(), 0u); }

TEST(gl_extensions, the_version_is_ten_times_the_major_plus_the_minor_the_context_reports)
{ GlExtensions extensions;
  { GlExtensionsProbe probe(extensions, 4, 6, listed, 2);
    CHECK_EQ(extensions.version(), 46u); }
  { GlExtensionsProbe probe(extensions, 3, 3, listed, 2);
    CHECK_EQ(extensions.version(), 33u); } }

TEST(gl_extensions, lists_exactly_the_names_the_context_reports)
{ GlExtensions      extensions;
  GlExtensionsProbe probe(extensions, 4, 6, listed, 2);
  CHECK(extensions.lists("GL_ARB_robustness"));
  CHECK(extensions.lists("GL_KHR_debug"));
  CHECK(!extensions.lists("GL_KHR_robustness"));
  CHECK(!extensions.lists("GL_ARB_robust")); }
