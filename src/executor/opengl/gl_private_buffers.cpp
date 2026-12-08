#include "executor/opengl/gl_private_buffers.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/shim/gl_shared_buffer.hpp"

namespace av {

GlPrivateBuffers::GlPrivateBuffers(const glproto::RealGl &gl) : gl_(gl), own_(), table_(&own_)
{
    AV_SCOPE("GlPrivateBuffers::GlPrivateBuffers");
}

void GlPrivateBuffers::join(GlReservedBuffers &group)
{
    AV_SCOPE("GlPrivateBuffers::join");
    part();
    table_ = &group;
}

void GlPrivateBuffers::part()
{
    AV_SCOPE("GlPrivateBuffers::part");
    table_->release_all(this);
    table_ = &own_;
}

bool GlPrivateBuffers::make(GLuint &name)
{
    AV_SCOPE("GlPrivateBuffers::make");
    name = 0u;
    auto *const create = gl_.glCreateBuffers != nullptr ? gl_.glCreateBuffers : gl_.glGenBuffers;
    if (create == nullptr || gl_.glDeleteBuffers == nullptr) return false;
    GlReservedBuffers::Hold hold(*table_);
    GLuint made = 0u;
    create(1, &made);
    if (made == 0u) return false;
    if (hold.reserve(this, made) != Status::ok) {
        gl_.glDeleteBuffers(1, &made);
        return false;
    }
    name = made;
    return true;
}

bool GlPrivateBuffers::make_over(GlSharedBuffer &shared, int fd, uint64_t size, uint32_t &memory, uint32_t &buffer)
{
    AV_SCOPE("GlPrivateBuffers::make_over");
    GlReservedBuffers::Hold hold(*table_);
    uint32_t made_memory = 0u, made = 0u;
    if (!shared.make(fd, size, made_memory, made)) return false;
    if (hold.reserve(this, made) != Status::ok) {
        shared.destroy(made_memory, made);
        return false;
    }
    memory = made_memory;
    buffer = made;
    return true;
}

// A name this context no longer holds may already be another object of the share group, so only a held name is
// deleted.
void GlPrivateBuffers::destroy(GLuint name)
{
    AV_SCOPE("GlPrivateBuffers::destroy");
    GlReservedBuffers::Hold hold(*table_);
    if (hold.release(this, name) && gl_.glDeleteBuffers != nullptr) gl_.glDeleteBuffers(1, &name);
}

void GlPrivateBuffers::destroy_over(GlSharedBuffer &shared, uint32_t memory, uint32_t buffer)
{
    AV_SCOPE("GlPrivateBuffers::destroy_over");
    GlReservedBuffers::Hold hold(*table_);
    if (hold.release(this, buffer)) shared.destroy(memory, buffer);
}

void GlPrivateBuffers::forget(GLuint name)
{
    AV_SCOPE("GlPrivateBuffers::forget");
    GlReservedBuffers::Hold hold(*table_);
    static_cast<void>(hold.release(this, name));
}

void GlPrivateBuffers::spare(GLsizei count, const GLuint *names)
{
    AV_SCOPE("GlPrivateBuffers::spare");
    if (names == nullptr || gl_.glDeleteBuffers == nullptr) return;
    GlReservedBuffers::Hold hold(*table_);
    GLuint  freed[deleted_at_once];
    GLsizei held = 0;
    for (GLsizei at = 0; at < count; at++) {
        if (names[at] == 0u || hold.reserved(names[at])) continue;
        freed[held++] = names[at];
        if (held < deleted_at_once) continue;
        gl_.glDeleteBuffers(held, freed);
        held = 0;
    }
    if (held != 0) gl_.glDeleteBuffers(held, freed);
}

bool GlPrivateBuffers::holds(GLuint name)
{
    AV_SCOPE("GlPrivateBuffers::holds");
    const GlReservedBuffers::Hold hold(*table_);
    return hold.reserved(name);
}

bool GlPrivateBuffers::invariants_hold()
{
    AV_SCOPE("GlPrivateBuffers::invariants_hold");
    return (table_ == &own_ || own_.count() == 0u) && table_->invariants_hold();
}

}
