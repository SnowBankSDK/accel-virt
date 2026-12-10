#include "executor/shim/gl_level_read.hpp"

#include "core/log/log_line.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/shim/gl_extensions.hpp"

namespace av {

namespace {
constexpr uint32_t first_version_with_core_read = 45u;

}

GlLevelRead::GlLevelRead() : name_(nullptr), version_(0u), resolved_(false)
{
    AV_SCOPE("GlLevelRead::GlLevelRead");
}

void GlLevelRead::choose(const GlExtensions &extensions)
{
    AV_SCOPE("GlLevelRead::choose");
    version_ = extensions.version();
    resolved_ = false;
    if (extensions.lists("GL_ARB_robustness"))
        name_ = "glGetnTexImageARB";
    else
        name_ = version_ >= first_version_with_core_read ? "glGetnTexImage" : nullptr;
}

// The context's list and version promise the name; only resolving it tells whether the driver keeps the promise.
void GlLevelRead::resolved(bool found)
{
    AV_SCOPE("GlLevelRead::resolved");
    resolved_ = found && name_ != nullptr;
}

const char *GlLevelRead::name() const
{
    AV_SCOPE("GlLevelRead::name");
    return name_;
}

void GlLevelRead::report(DriverLog &lines) const
{
    AV_SCOPE("GlLevelRead::report");
    if (name_ != nullptr) {
        if (resolved_) return;
        LogLine(lines)
            .text("GL textures are not shared with OpenCL by copy: the host GL context promises ")
            .text(name_)
            .text(" and resolves no such function")
            .write();
        return;
    }
    LogLine(lines)
        .text("GL textures are not shared with OpenCL by copy: the host GL context lists no GL_ARB_robustness and "
              "reports OpenGL ")
        .tenths(version_)
        .text(", below 4.5")
        .write();
}

}
