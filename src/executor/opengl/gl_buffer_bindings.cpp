#include "executor/opengl/gl_buffer_bindings.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/opengl/gl_store_book.hpp"
#include "proto/generated/opengl/gl_sizes.h"

namespace av {

namespace {

constexpr uint32_t element_array_buffer = 0x8893u;
constexpr uint32_t transform_feedback_buffer = 0x8C8Eu;
constexpr uint32_t vertex_array_binding = 0x85B5u;

// GL 4.6 Table 6.1, the targets glproto::buffer_target_binding reads back; the element array's binding is the bound
// vertex array's and is kept per vertex array instead.
constexpr uint32_t generic_targets[GlBufferBindings::targets] = {
    0x8892u, 0x8893u, 0x88EBu, 0x88ECu, 0x8A11u, 0x8C2Au, 0x8C8Eu, 0x8F36u,
    0x8F37u, 0x8F3Fu, 0x90D2u, 0x90EEu, 0x9192u, 0x92C0u, 0x80EEu,
};

uint32_t slot_of(uint32_t target)
{
    AV_SCOPE("slot_of");
    for (uint32_t slot = 0u; slot < GlBufferBindings::targets; slot++)
        if (generic_targets[slot] == target) return slot;
    return GlBufferBindings::targets;
}

GlBufferBindings &bindings_of(void *user)
{
    AV_SCOPE("bindings_of");
    return *static_cast<GlBufferBindings *>(user);
}

bool hook_bind_buffer(void *user, GLenum target, GLuint buffer)
{
    AV_SCOPE("hook_bind_buffer");
    bindings_of(user).bind(target, buffer);
    return true;
}

// An indexed bind sets the generic binding too (GL 4.6 6.1.1), unless the GL refuses its index, range or alignment.
bool hook_bind_buffer_base(void *user, GLenum target, GLuint, GLuint)
{
    AV_SCOPE("hook_bind_buffer_base");
    bindings_of(user).unlearn(target);
    return true;
}

bool hook_bind_buffer_range(void *user, GLenum target, GLuint, GLuint, GLintptr, GLsizeiptr)
{
    AV_SCOPE("hook_bind_buffer_range");
    bindings_of(user).unlearn(target);
    return true;
}

bool hook_bind_vertex_array(void *user, GLuint array)
{
    AV_SCOPE("hook_bind_vertex_array");
    bindings_of(user).bind_vertex_array(array);
    return true;
}

bool hook_vertex_array_element_buffer(void *user, GLuint array, GLuint buffer)
{
    AV_SCOPE("hook_vertex_array_element_buffer");
    bindings_of(user).attach_elements(array, buffer);
    return true;
}

bool hook_delete_vertex_arrays(void *user, GLsizei count, const GLuint *arrays)
{
    AV_SCOPE("hook_delete_vertex_arrays");
    bindings_of(user).forget_vertex_arrays(count, arrays);
    return true;
}

// Whether the generic transform feedback binding belongs to the transform feedback object is read differently by
// drivers, so a change of object has it asked again.
bool hook_bind_transform_feedback(void *user, GLenum, GLuint)
{
    AV_SCOPE("hook_bind_transform_feedback");
    bindings_of(user).unlearn(transform_feedback_buffer);
    return true;
}

bool hook_delete_transform_feedbacks(void *user, GLsizei, const GLuint *)
{
    AV_SCOPE("hook_delete_transform_feedbacks");
    bindings_of(user).unlearn(transform_feedback_buffer);
    return true;
}

// The client attribute stack restores or resets the vertex array and pixel buffer bindings of the compatibility
// profile by mask; every binding is asked again rather than the stack kept here.
bool hook_pop_client_attrib(void *user)
{
    AV_SCOPE("hook_pop_client_attrib");
    bindings_of(user).restart();
    return true;
}

bool hook_client_attrib_default(void *user, GLbitfield)
{
    AV_SCOPE("hook_client_attrib_default");
    bindings_of(user).restart();
    return true;
}

}

GlBufferBindings::GlBufferBindings(BlockSource &blocks, glproto::RealGl &gl, GlStoreBook &stores)
    : gl_(gl), stores_(stores), buffers_{}, vertex_array_(unknown), elements_(blocks, Pool::paged)
{
    AV_SCOPE("GlBufferBindings::GlBufferBindings");
    restart();
}

void GlBufferBindings::install()
{
    AV_SCOPE("GlBufferBindings::install");
    gl_.av_binding_user = this;
    gl_.av_hook_glBindBuffer = hook_bind_buffer;
    gl_.av_hook_glBindBufferBase = hook_bind_buffer_base;
    gl_.av_hook_glBindBufferRange = hook_bind_buffer_range;
    gl_.av_hook_glBindVertexArray = hook_bind_vertex_array;
    gl_.av_hook_glVertexArrayElementBuffer = hook_vertex_array_element_buffer;
    gl_.av_hook_glDeleteVertexArrays = hook_delete_vertex_arrays;
    gl_.av_hook_glBindTransformFeedback = hook_bind_transform_feedback;
    gl_.av_hook_glDeleteTransformFeedbacks = hook_delete_transform_feedbacks;
    gl_.av_hook_glPopClientAttrib = hook_pop_client_attrib;
    gl_.av_hook_glClientAttribDefaultEXT = hook_client_attrib_default;
    gl_.av_hook_glPushClientAttribDefaultEXT = hook_client_attrib_default;
}

void GlBufferBindings::restart()
{
    AV_SCOPE("GlBufferBindings::restart");
    for (uint32_t &buffer : buffers_) buffer = unknown;
    vertex_array_ = unknown;
    elements_.clear();
}

bool GlBufferBindings::bound(uint32_t target, uint32_t &buffer)
{
    AV_SCOPE("GlBufferBindings::bound");
    buffer = 0u;
    const uint32_t binding = glproto::buffer_target_binding(target);
    const uint32_t slot = slot_of(target);
    if (binding == 0u || slot == targets) return false;
    if (target == element_array_buffer) {
        const uint32_t        array = vertex_array();
        const uint32_t *const kept = elements_.find(array);
        buffer = kept != nullptr ? *kept : asked(binding);
        if (kept == nullptr) keep_elements(array, buffer);
        return true;
    }
    if (buffers_[slot] == unknown) buffers_[slot] = asked(binding);
    buffer = buffers_[slot];
    return true;
}

// GL 4.6 6.1: BindBuffer refuses a name that is no buffer in the core profile and makes one in the compatibility
// profile, so a name the share group holds no store for may or may not be bound once the call is done.
void GlBufferBindings::bind(uint32_t target, uint32_t buffer)
{
    AV_SCOPE("GlBufferBindings::bind");
    const uint32_t slot = slot_of(target);
    if (slot == targets) return;
    const uint32_t kept = certain(buffer) ? buffer : unknown;
    if (target != element_array_buffer) {
        buffers_[slot] = kept;
        return;
    }
    keep_elements(vertex_array(), kept);
}

// GL 4.6 10.3.1: BindVertexArray refuses a name GenVertexArrays did not return; one whose element binding is kept here
// was bound before and is not deleted, since vertex arrays are not shared.
void GlBufferBindings::bind_vertex_array(uint32_t array)
{
    AV_SCOPE("GlBufferBindings::bind_vertex_array");
    vertex_array_ = array == 0u || elements_.find(array) != nullptr ? array : unknown;
}

// VertexArrayElementBuffer refuses a vertex array that is not an object yet and a buffer that is none (GL 4.6 10.3.1).
void GlBufferBindings::attach_elements(uint32_t array, uint32_t buffer)
{
    AV_SCOPE("GlBufferBindings::attach_elements");
    if (array != 0u && elements_.find(array) != nullptr && certain(buffer))
        keep_elements(array, buffer);
    else
        static_cast<void>(elements_.erase(array));
}

// An unknown element binding is not kept, and room the books lack leaves it to be asked.
void GlBufferBindings::keep_elements(uint32_t array, uint32_t buffer)
{
    AV_SCOPE("GlBufferBindings::keep_elements");
    if (buffer == unknown) {
        static_cast<void>(elements_.erase(array));
        return;
    }
    uint32_t *const kept = elements_.find(array);
    if (kept != nullptr) {
        *kept = buffer;
        return;
    }
    uint32_t slot = 0u;
    static_cast<void>(elements_.insert(array, buffer, slot));
}

bool GlBufferBindings::certain(uint32_t buffer)
{
    AV_SCOPE("GlBufferBindings::certain");
    return buffer == 0u || stores_.holds(buffer);
}

// GL 4.6 5.1.2: a deleted buffer leaves every binding of the context that deletes it, the bound vertex array's element
// binding among them, and stays attached to the vertex arrays that are not bound.
void GlBufferBindings::forget_buffers(int32_t count, const uint32_t *buffers)
{
    AV_SCOPE("GlBufferBindings::forget_buffers");
    if (buffers == nullptr) return;
    uint32_t *const elements_bound = elements_.find(vertex_array());
    for (int32_t at = 0; at < count; at++) {
        if (buffers[at] == 0u) continue;
        for (uint32_t &buffer : buffers_)
            if (buffer == buffers[at]) buffer = 0u;
        if (elements_bound != nullptr && *elements_bound == buffers[at]) *elements_bound = 0u;
    }
}

// GL 4.6 10.3.1: deleting the bound vertex array binds zero in its place.
void GlBufferBindings::forget_vertex_arrays(int32_t count, const uint32_t *arrays)
{
    AV_SCOPE("GlBufferBindings::forget_vertex_arrays");
    if (arrays == nullptr) return;
    for (int32_t at = 0; at < count; at++) {
        if (arrays[at] == 0u) continue;
        static_cast<void>(elements_.erase(arrays[at]));
        if (vertex_array_ == arrays[at]) vertex_array_ = 0u;
    }
}

void GlBufferBindings::unlearn(uint32_t target)
{
    AV_SCOPE("GlBufferBindings::unlearn");
    const uint32_t slot = slot_of(target);
    if (slot != targets) buffers_[slot] = unknown;
}

uint32_t GlBufferBindings::asked(uint32_t binding)
{
    AV_SCOPE("GlBufferBindings::asked");
    GLint name = 0;
    if (gl_.glGetIntegerv != nullptr) gl_.glGetIntegerv(binding, &name);
    return name > 0 ? static_cast<uint32_t>(name) : 0u;
}

uint32_t GlBufferBindings::vertex_array()
{
    AV_SCOPE("GlBufferBindings::vertex_array");
    if (vertex_array_ == unknown) vertex_array_ = asked(vertex_array_binding);
    return vertex_array_;
}

bool GlBufferBindings::invariants_hold() const
{
    AV_SCOPE("GlBufferBindings::invariants_hold");
    return elements_.invariants_hold();
}

}
