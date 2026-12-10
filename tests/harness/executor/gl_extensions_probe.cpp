#include "harness/executor/gl_extensions_probe.hpp"

namespace av {

namespace {
constexpr GLenum num_extensions = 0x821Du;
constexpr GLenum major_version = 0x821Bu;
constexpr GLenum minor_version = 0x821Cu;

const GlExtensionsProbe *answering = nullptr;

void APIENTRY answer_integer(GLenum name, GLint *value)
{
    if (name == num_extensions) *value = answering->count;
    if (name == major_version) *value = answering->major;
    if (name == minor_version) *value = answering->minor;
}

const GLubyte *APIENTRY answer_string(GLenum, GLuint index)
{
    return reinterpret_cast<const GLubyte *>(answering->names[index]);
}

}

GlExtensionsProbe::GlExtensionsProbe(GlExtensions &target, int32_t major_answer, int32_t minor_answer,
                                     const char *const *listed, int32_t listed_count)
    : extensions(target), major(major_answer), minor(minor_answer), names(listed), count(listed_count)
{
    answering = this;
    extensions.get_integerv_ = answer_integer;
    extensions.get_stringi_ = answer_string;
}

GlExtensionsProbe::~GlExtensionsProbe()
{
    extensions.get_integerv_ = nullptr;
    extensions.get_stringi_ = nullptr;
    answering = nullptr;
}

}
