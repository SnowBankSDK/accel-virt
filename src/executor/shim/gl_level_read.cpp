#include "executor/shim/gl_level_read.hpp"

#include "core/log/log_line.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/shim/gl_extensions.hpp"

namespace av {

namespace {
constexpr uint32_t first_version_with_core_read = 45u;

}

GlLevelRead::GlLevelRead() : name_(nullptr), version_(0u)
{
    AV_SCOPE("GlLevelRead::GlLevelRead");
}

void GlLevelRead::choose(const GlExtensions &extensions)
{
    AV_SCOPE("GlLevelRead::choose");
    version_ = extensions.version();
    if (extensions.lists("GL_ARB_robustness"))
        name_ = "glGetnTexImageARB";
    else
        name_ = version_ >= first_version_with_core_read ? "glGetnTexImage" : nullptr;
}

const char *GlLevelRead::name() const
{
    AV_SCOPE("GlLevelRead::name");
    return name_;
}

void GlLevelRead::report(DriverLog &lines) const
{
    AV_SCOPE("GlLevelRead::report");
    if (name_ != nullptr) return;
    LogLine(lines)
        .text("GL textures are not shared with OpenCL by copy: the host GL context lists no GL_ARB_robustness and "
              "reports OpenGL ")
        .tenths(version_)
        .text(", below 4.5")
        .write();
}

}
