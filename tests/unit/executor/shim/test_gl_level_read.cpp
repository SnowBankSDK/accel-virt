#include "core/log/driver_log.hpp"
#include "executor/shim/gl_extensions.hpp"
#include "executor/shim/gl_level_read.hpp"
#include "harness/executor/gl_extensions_probe.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"

#include <cstdint>
#include <cstring>

using av::DriverLog;
using av::GlExtensions;
using av::GlExtensionsProbe;
using av::GlLevelRead;
using av::RecordingLog;

namespace {

constexpr const char *arb = "glGetnTexImageARB";
constexpr const char *core = "glGetnTexImage";
constexpr const char *none = nullptr;

constexpr const char *radeonsi_list[] = {"GL_ARB_ES3_compatibility", "GL_ARB_robustness", "GL_KHR_debug",
                                         "GL_KHR_robustness"};
constexpr const char *without_robustness[] = {"GL_ARB_ES3_compatibility", "GL_KHR_debug"};
constexpr const char *only_near_names[] = {"GL_ARB_robustness_isolation", "GL_ARB_robustness_application_isolation",
                                           "GL_EXT_robustness", "GL_KHR_robustness"};
constexpr const char *robustness_alone[] = {"GL_ARB_robustness"};

struct HostContext {
    std::int32_t       major;
    std::int32_t       minor;
    const char *const *names;
    std::int32_t       count;
};

template <std::int32_t count>
HostContext context(std::int32_t major, std::int32_t minor, const char *const (&names)[count])
{
    return HostContext{major, minor, names, count};
}

HostContext listing_nothing(std::int32_t major, std::int32_t minor)
{
    return HostContext{major, minor, nullptr, 0};
}

void choose(GlLevelRead &read, const HostContext &host)
{
    GlExtensions      extensions;
    GlExtensionsProbe probe(extensions, host.major, host.minor, host.names, host.count);
    read.choose(extensions);
}

bool names(const GlLevelRead &read, const char *expected)
{
    if (read.name() == nullptr || expected == nullptr) return read.name() == expected;
    return std::strcmp(read.name(), expected) == 0;
}

bool picks(const HostContext &host, const char *expected)
{
    GlLevelRead read;
    choose(read, host);
    return names(read, expected);
}

}

TEST(gl_level_read, the_arb_name_is_read_whenever_the_context_lists_gl_arb_robustness)
{ CHECK(picks(context(4, 6, radeonsi_list), arb));
  CHECK(picks(context(4, 5, radeonsi_list), arb));
  CHECK(picks(context(4, 4, radeonsi_list), arb));
  CHECK(picks(context(3, 3, robustness_alone), arb));
  CHECK(picks(context(5, 0, robustness_alone), arb)); }

TEST(gl_level_read, the_core_name_is_read_only_from_4_5_on_and_only_without_the_extension)
{ CHECK(picks(context(4, 6, without_robustness), core));
  CHECK(picks(context(4, 5, without_robustness), core));
  CHECK(picks(context(5, 0, without_robustness), core));
  CHECK(picks(listing_nothing(4, 5), core));
  CHECK(picks(context(4, 4, without_robustness), none));
  CHECK(picks(context(3, 3, without_robustness), none)); }

TEST(gl_level_read, a_name_that_only_starts_like_the_extension_does_not_count_as_listing_it)
{ CHECK(picks(context(4, 6, only_near_names), core));
  CHECK(picks(context(4, 4, only_near_names), none)); }

TEST(gl_level_read, a_context_with_neither_the_extension_nor_4_5_gets_no_read)
{ CHECK(picks(listing_nothing(4, 4), none));
  CHECK(picks(listing_nothing(3, 3), none));
  CHECK(picks(listing_nothing(0, 0), none));
  GlExtensions unconfigured;
  GlLevelRead  read;
  read.choose(unconfigured);
  CHECK(names(read, none)); }

TEST(gl_level_read, choosing_again_answers_for_the_new_context_alone)
{ GlLevelRead read;
  choose(read, context(4, 6, radeonsi_list));
  CHECK(names(read, arb));
  choose(read, context(4, 4, without_robustness));
  CHECK(names(read, none));
  choose(read, context(4, 6, without_robustness));
  CHECK(names(read, core));
  choose(read, listing_nothing(3, 3));
  CHECK(names(read, none)); }

TEST(gl_level_read, a_context_with_no_read_logs_one_line_naming_the_extension_and_version)
{ RecordingLog log;
  DriverLog    lines(log, "avcl: ");
  GlLevelRead  read;
  choose(read, context(4, 4, without_robustness));
  read.report(lines);
  CHECK_EQ(log.lines(), 1u);
  CHECK_EQ(log.holding("GL_ARB_robustness"), 1u);
  CHECK_EQ(log.holding("OpenGL 4.4"), 1u); }

TEST(gl_level_read, a_context_with_a_read_logs_nothing)
{ RecordingLog log;
  DriverLog    lines(log, "avcl: ");
  GlLevelRead  read;
  choose(read, context(4, 6, radeonsi_list));
  read.resolved(true);
  read.report(lines);
  choose(read, context(4, 6, without_robustness));
  read.resolved(true);
  read.report(lines);
  CHECK_EQ(log.lines(), 0u); }

TEST(gl_level_read, a_promised_read_that_does_not_resolve_logs_one_line_naming_the_function)
{ RecordingLog log;
  DriverLog    lines(log, "avcl: ");
  GlLevelRead  read;
  choose(read, context(4, 4, radeonsi_list));
  read.resolved(false);
  read.report(lines);
  CHECK_EQ(log.lines(), 1u);
  CHECK_EQ(log.holding("glGetnTexImageARB"), 1u);
  choose(read, context(4, 6, without_robustness));
  read.report(lines);
  CHECK_EQ(log.lines(), 2u);
  CHECK_EQ(log.holding("promises glGetnTexImage and"), 1u); }

TEST(gl_level_read, a_read_is_not_resolved_until_told_and_never_without_a_name)
{ RecordingLog log;
  DriverLog    lines(log, "avcl: ");
  GlLevelRead  read;
  choose(read, context(4, 6, radeonsi_list));
  read.resolved(true);
  choose(read, context(4, 6, radeonsi_list));
  read.report(lines);
  CHECK_EQ(log.lines(), 1u);
  choose(read, context(4, 4, without_robustness));
  read.resolved(true);
  read.report(lines);
  CHECK_EQ(log.lines(), 2u);
  CHECK_EQ(log.holding("below 4.5"), 1u); }
