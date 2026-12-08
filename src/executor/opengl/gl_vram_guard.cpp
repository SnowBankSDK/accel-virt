#include "executor/opengl/gl_vram_guard.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/opengl/gl_buffer_bindings.hpp"
#include "executor/opengl/gl_error_queue.hpp"
#include "executor/opengl/gl_texture_shape.hpp"
#include "executor/opengl/gl_texture_targets.hpp"
#include "executor/byte_ledger.hpp"

namespace av {

namespace {

using glproto::VramAct;

constexpr uint32_t gl_invalid_enum = 0x0500u;
constexpr uint32_t gl_out_of_memory = 0x0505u;
constexpr uint32_t gl_texture_2d = 0x0DE1u;
constexpr uint32_t gl_cube_face_first = 0x8515u, gl_cube_face_last = 0x851Au;
constexpr uint32_t gl_renderbuffer_binding = 0x8CA7u;
constexpr GLenum   gl_active_texture = 0x84E0u;
constexpr GLenum   gl_texture_sparse = 0x91A6u;
constexpr uint32_t whole_storage = 0xFFu;
constexpr int64_t  largest_region = int64_t{1} << 31u;
constexpr uint64_t unknown_texel_bytes = 4u;
constexpr uint32_t cube_binding = 0x8514u;
constexpr uint32_t pixel_pack_target = 0x88EBu, pixel_unpack_target = 0x88ECu;
constexpr uint64_t read_usages[] = {0x88E1u, 0x88E5u, 0x88E9u};
constexpr uint64_t host_storage_flags = 0x1u | 0x2u | 0x40u | 0x80u | 0x200u;

uint64_t saturating_product(uint64_t first, uint64_t second)
{
    AV_SCOPE("saturating_product");
    uint64_t product = 0u;
    return __builtin_mul_overflow(first, second, &product) ? UINT64_MAX : product;
}

bool hook_vram(void *user, uint32_t command, const uint64_t *args)
{
    AV_SCOPE("hook_vram");
    return static_cast<GlVramGuard *>(user)->admit(command, args);
}

void settle_vram(void *user)
{
    AV_SCOPE("settle_vram");
    static_cast<GlVramGuard *>(user)->settle();
}

bool resident_usage(uint32_t target, uint64_t usage)
{
    AV_SCOPE("resident_usage");
    if (target == pixel_pack_target || target == pixel_unpack_target) return true;
    for (const uint64_t read : read_usages)
        if (usage == read) return true;
    return false;
}

bool resident_storage(uint32_t target, uint64_t flags)
{
    AV_SCOPE("resident_storage");
    return target == pixel_pack_target || target == pixel_unpack_target || (flags & host_storage_flags) != 0u;
}

bool cube_face(uint32_t target)
{
    AV_SCOPE("cube_face");
    return target >= gl_cube_face_first && target <= gl_cube_face_last;
}

uint64_t unshaped_bytes(uint64_t width, uint64_t height, uint64_t depth, uint64_t samples)
{
    AV_SCOPE("unshaped_bytes");
    return saturating_product(saturating_product(saturating_product(width, height), saturating_product(depth, samples)),
                              unknown_texel_bytes);
}

}

GlVramGuard::Call::Call(const glproto::VramLayout &layout, const uint64_t *args) : layout_(layout), args_(args)
{
    AV_SCOPE("GlVramGuard::Call::Call");
}

VramAct GlVramGuard::Call::act() const
{
    AV_SCOPE("GlVramGuard::Call::act");
    return layout_.act;
}

bool GlVramGuard::Call::has(glproto::VramSlot slot) const
{
    AV_SCOPE("GlVramGuard::Call::has");
    return layout_.at[slot] != glproto::kVramNone;
}

uint64_t GlVramGuard::Call::at(glproto::VramSlot slot, uint64_t absent) const
{
    AV_SCOPE("GlVramGuard::Call::at");
    return has(slot) ? args_[layout_.at[slot]] : absent;
}

uint32_t GlVramGuard::Call::word(glproto::VramSlot slot) const
{
    AV_SCOPE("GlVramGuard::Call::word");
    return static_cast<uint32_t>(at(slot, 0u));
}

int64_t GlVramGuard::Call::signed_at(glproto::VramSlot slot, int64_t absent) const
{
    AV_SCOPE("GlVramGuard::Call::signed_at");
    return static_cast<int64_t>(at(slot, static_cast<uint64_t>(absent)));
}

GlVramGuard::GlVramGuard(BlockSource &blocks, glproto::RealGl &gl, const GlBufferBindings &bindings, GlErrorQueue &errors,
                         GlTextureTargets &targets)
    : gl_(gl), bindings_(bindings), errors_(errors), targets_(targets), own_(blocks), books_(&own_), pending_(),
      vram_(nullptr), host_(nullptr)
{
    AV_SCOPE("GlVramGuard::GlVramGuard");
    static_cast<void>(own_.enter(nullptr, nullptr));
}

void GlVramGuard::bind(ByteLedger *vram, ByteLedger *host)
{
    AV_SCOPE("GlVramGuard::bind");
    vram_ = vram;
    host_ = host;
    books_->leave();
    books_ = &own_;
    static_cast<void>(own_.enter(vram, host));
}

void GlVramGuard::install()
{
    AV_SCOPE("GlVramGuard::install");
    gl_.av_vram_user = this;
    gl_.av_vram_hook = hook_vram;
    gl_.av_vram_settle = settle_vram;
}

// A context that cannot share its group's books, which draw on another GPU's ledgers, keeps its own.
void GlVramGuard::join(GlVramBooks &group)
{
    AV_SCOPE("GlVramGuard::join");
    if (books_ == &group || !group.enter(vram_, host_)) return;
    books_->leave();
    books_ = &group;
}

void GlVramGuard::part()
{
    AV_SCOPE("GlVramGuard::part");
    books_->leave();
    books_ = &own_;
    static_cast<void>(own_.enter(vram_, host_));
}

void GlVramGuard::abandon()
{
    AV_SCOPE("GlVramGuard::abandon");
    books_->abandon();
    books_ = &own_;
    static_cast<void>(own_.enter(vram_, host_));
}

bool GlVramGuard::refuse()
{
    AV_SCOPE("GlVramGuard::refuse");
    errors_.record(gl_out_of_memory);
    return false;
}

uint32_t GlVramGuard::bound(uint32_t binding)
{
    AV_SCOPE("GlVramGuard::bound");
    if (gl_.glGetIntegerv == nullptr) return 0u;
    GLint name = 0;
    gl_.glGetIntegerv(binding, &name);
    return name > 0 ? static_cast<uint32_t>(name) : 0u;
}

// A unit the driver will not make active names no texture: it refuses the command that names that unit too.
uint32_t GlVramGuard::bound_on(uint32_t unit, uint32_t binding)
{
    AV_SCOPE("GlVramGuard::bound_on");
    if (gl_.glActiveTexture == nullptr || gl_.glGetIntegerv == nullptr) return 0u;
    errors_.collect();
    GLint active = 0;
    gl_.glGetIntegerv(gl_active_texture, &active);
    gl_.glActiveTexture(unit);
    GLint reached = 0;
    gl_.glGetIntegerv(gl_active_texture, &reached);
    const uint32_t name = static_cast<uint32_t>(reached) == unit ? bound(binding) : 0u;
    gl_.glActiveTexture(static_cast<GLenum>(active));
    static_cast<void>(errors_.drain());
    return name;
}

uint32_t GlVramGuard::texture(const Call &call, uint32_t binding)
{
    AV_SCOPE("GlVramGuard::texture");
    if (call.has(glproto::kVramObject)) return call.word(glproto::kVramObject);
    if (call.has(glproto::kVramUnit)) return bound_on(call.word(glproto::kVramUnit), binding);
    return bound(binding);
}

// Whether a texture is sparse is the driver's to say when its storage is made, rather than followed through every
// glTexParameter spelling that can set it: a texture wrongly thought sparse would be stored whole and charged
// nothing. A driver that cannot answer has no sparse textures, or is answered for by the dense charge.
bool GlVramGuard::sparse(const Call &call, uint32_t name, uint32_t target)
{
    AV_SCOPE("GlVramGuard::sparse");
    errors_.collect();
    GLint answer = 0;
    if (!call.has(glproto::kVramObject)) {
        if (gl_.glGetTexParameteriv != nullptr) gl_.glGetTexParameteriv(target, gl_texture_sparse, &answer);
    } else if (gl_.glGetTextureParameteriv != nullptr) {
        gl_.glGetTextureParameteriv(name, gl_texture_sparse, &answer);
    }
    return errors_.drain() == 0u && answer != 0;
}

bool GlVramGuard::buffer_bytes(uint32_t name, uint64_t size, bool resident)
{
    AV_SCOPE("GlVramGuard::buffer_bytes");
    return pending_.raise(Kind::host_buffer, name, 0u, resident ? size : 0u) &&
           pending_.raise(Kind::buffer, name, 0u, size);
}

bool GlVramGuard::buffer(const Call &call, bool resident)
{
    AV_SCOPE("GlVramGuard::buffer");
    uint32_t name = call.word(glproto::kVramObject);
    if (!call.has(glproto::kVramObject) && !bindings_.bound(call.word(glproto::kVramTarget), name)) {
        errors_.record(gl_invalid_enum);
        return false;
    }
    const int64_t size = call.signed_at(glproto::kVramBytes, 0);
    if (name == 0u || size < 0) return true;
    return buffer_bytes(name, static_cast<uint64_t>(size), resident) || refuse();
}

bool GlVramGuard::image(const Call &call)
{
    AV_SCOPE("GlVramGuard::image");
    const uint32_t       target = call.word(glproto::kVramTarget);
    const bool           face = cube_face(target);
    const uint64_t       width = call.at(glproto::kVramWidth, 1u), height = call.at(glproto::kVramHeight, 1u);
    const uint64_t       depth = call.at(glproto::kVramDepth, 1u), samples = call.at(glproto::kVramSamples, 1u);
    const GlTextureShape shape(face ? gl_texture_2d : target, call.word(glproto::kVramFormat), 1,
                               static_cast<int64_t>(samples), static_cast<int64_t>(width),
                               static_cast<int64_t>(height), static_cast<int64_t>(depth));
    uint32_t name = 0u, slot = 0u;
    if (!shape.valid() || !level_image(call, shape.binding(), name, slot)) return true;
    uint64_t bytes = shape.least_bytes();
    if (bytes == UINT64_MAX) bytes = unshaped_bytes(width, height, depth, samples);
    return pending_.raise(Kind::texture, name, slot, bytes) || refuse();
}

// A command that specifies one level of one image names a cube map's face by the face's target, which is an image of
// the cube map bound at GL_TEXTURE_CUBE_MAP with a row of its own beside the other faces' at that level.
bool GlVramGuard::level_image(const Call &call, uint32_t binding, uint32_t &name, uint32_t &slot)
{
    AV_SCOPE("GlVramGuard::level_image");
    const uint32_t target = call.word(glproto::kVramTarget);
    const uint32_t level = call.word(glproto::kVramLevel);
    if (level >= GlTextureShape::most_levels) return false;
    const bool face = cube_face(target);
    name = texture(call, face ? cube_binding : binding);
    slot = face ? level + GlTextureShape::most_levels * (target - gl_cube_face_first + 1u) : level;
    return name != 0u;
}

// A texture named without its target, as core direct state access names one, is charged by the target the driver
// holds for it, so a cube map or an array costs its faces and layers, not one flat image or a shrinking volume.
bool GlVramGuard::storage(const Call &call)
{
    AV_SCOPE("GlVramGuard::storage");
    const bool     named = call.has(glproto::kVramObject) && !call.has(glproto::kVramTarget);
    const uint32_t texture_name = call.word(glproto::kVramObject);
    if (named && texture_name == 0u) return true;
    const uint32_t       target = named ? targets_.target_of(texture_name) : call.word(glproto::kVramTarget);
    const uint32_t       format = call.word(glproto::kVramFormat);
    const uint64_t       width = call.at(glproto::kVramWidth, 1u), height = call.at(glproto::kVramHeight, 1u);
    const uint64_t       depth = call.at(glproto::kVramDepth, 1u), samples = call.at(glproto::kVramSamples, 1u);
    const GlTextureShape shape(target, format, static_cast<int64_t>(call.at(glproto::kVramLevels, 1u)),
                               static_cast<int64_t>(samples), static_cast<int64_t>(width),
                               static_cast<int64_t>(height), static_cast<int64_t>(depth));
    if (!shape.valid()) return true;
    const uint32_t name = texture(call, shape.binding());
    if (name == 0u) return true;
    if (sparse(call, name, target)) {
        const GlTextureShape texel(target, format, 1, 1, 1, 1, 1);
        uint64_t             texel_bytes = texel.valid() ? texel.least_bytes() : UINT64_MAX;
        if (texel_bytes == UINT64_MAX || texel_bytes == 0u) texel_bytes = unknown_texel_bytes;
        pending_.mark(name, true, texel_bytes);
        return pending_.raise(Kind::texture, name, whole_storage, 0u) || refuse();
    }
    pending_.mark(name, false, 0u);
    uint64_t bytes = shape.least_bytes();
    if (bytes == UINT64_MAX) bytes = unshaped_bytes(width, height, depth, samples);
    return pending_.raise(Kind::texture, name, whole_storage, bytes) || refuse();
}

bool GlVramGuard::compressed(const Call &call)
{
    AV_SCOPE("GlVramGuard::compressed");
    const uint32_t       target = call.word(glproto::kVramTarget);
    const GlTextureShape shape(cube_face(target) ? gl_texture_2d : target, 0u, 1, 1, 1, 1, 1);
    const int64_t        bytes = call.signed_at(glproto::kVramBytes, 0);
    uint32_t             name = 0u, slot = 0u;
    if (bytes <= 0 || !shape.tracked() || !level_image(call, shape.binding(), name, slot)) return true;
    return pending_.raise(Kind::texture, name, slot, static_cast<uint64_t>(bytes)) || refuse();
}

bool GlVramGuard::renderbuffer(const Call &call)
{
    AV_SCOPE("GlVramGuard::renderbuffer");
    const uint32_t name =
        call.has(glproto::kVramObject) ? call.word(glproto::kVramObject) : bound(gl_renderbuffer_binding);
    if (name == 0u) return true;
    const uint64_t       asked = call.at(glproto::kVramSamples, 1u);
    const uint64_t       samples = asked != 0u ? asked : 1u;
    const uint64_t       width = call.at(glproto::kVramWidth, 1u), height = call.at(glproto::kVramHeight, 1u);
    const GlTextureShape shape(gl_texture_2d, call.word(glproto::kVramFormat), 1, static_cast<int64_t>(samples),
                               static_cast<int64_t>(width), static_cast<int64_t>(height), 1);
    if (!shape.valid()) return true;
    uint64_t bytes = shape.least_bytes();
    if (bytes == UINT64_MAX) bytes = unshaped_bytes(width, height, 1u, samples);
    return pending_.raise(Kind::renderbuffer, name, 0u, bytes) || refuse();
}

bool GlVramGuard::commitment(const Call &call)
{
    AV_SCOPE("GlVramGuard::commitment");
    const GlTextureShape shape(call.word(glproto::kVramTarget), 0u, 1, 1, 1, 1, 1);
    const uint32_t name = call.has(glproto::kVramObject) || shape.tracked() ? texture(call, shape.binding()) : 0u;
    const uint32_t level = call.word(glproto::kVramLevel);
    if (name == 0u || level >= GlTextureShape::most_levels) return true;
    uint64_t texel = 0u;
    if (!books_->texel_of(name, texel)) return true;
    const int64_t width = call.signed_at(glproto::kVramWidth, 1), height = call.signed_at(glproto::kVramHeight, 1);
    const int64_t depth = call.signed_at(glproto::kVramDepth, 1);
    if (width < 0 || height < 0 || depth < 0 || width >= largest_region || height >= largest_region ||
        depth >= largest_region)
        return true;
    const uint64_t region =
        saturating_product(saturating_product(static_cast<uint64_t>(width), static_cast<uint64_t>(height)),
                           saturating_product(static_cast<uint64_t>(depth), texel));
    const uint64_t before = books_->row(Kind::commitment, name, level);
    uint64_t       after = 0u;
    if (call.at(glproto::kVramCommit, 0u) != 0u) after = region > UINT64_MAX - before ? UINT64_MAX : before + region;
    else after = before > region ? before - region : 0u;
    return pending_.raise(Kind::commitment, name, level, after) || refuse();
}

void GlVramGuard::forget(const Call &call, Kind kind)
{
    AV_SCOPE("GlVramGuard::forget");
    books_->forget(kind, call.at(glproto::kVramCount, 0u),
                   reinterpret_cast<const uint32_t *>(static_cast<uintptr_t>(call.at(glproto::kVramNames, 0u))));
}

// What a command is charged waits for the driver's verdict (settle), which must be its own: the errors the guest's
// earlier commands left are moved to the guest's queue before the driver runs it.
bool GlVramGuard::admit(uint32_t command, const uint64_t *args)
{
    AV_SCOPE("GlVramGuard::admit");
    pending_.begin(*books_);
    if (vram_ == nullptr) return true;
    if (command >= glproto::kVramCommands) return refuse();
    if (!book(Call(glproto::kVramLayouts[command], args))) {
        pending_.undo();
        return false;
    }
    if (pending_.pending()) errors_.collect();
    return true;
}

void GlVramGuard::settle()
{
    AV_SCOPE("GlVramGuard::settle");
    if (!pending_.pending()) return;
    const uint32_t verdict = errors_.take();
    if (verdict == 0u) {
        pending_.keep();
        return;
    }
    errors_.record(verdict);
    pending_.undo();
}

bool GlVramGuard::book(const Call &call)
{
    AV_SCOPE("GlVramGuard::book");
    switch (call.act()) {
    case VramAct::buffer_data:
        return buffer(call, resident_usage(call.word(glproto::kVramTarget), call.at(glproto::kVramUsage, 0u)));
    case VramAct::buffer_storage:
        return buffer(call, resident_storage(call.word(glproto::kVramTarget), call.at(glproto::kVramUsage, 0u)));
    case VramAct::image: return image(call);
    case VramAct::storage: return storage(call);
    case VramAct::compressed: return compressed(call);
    case VramAct::renderbuffer: return renderbuffer(call);
    case VramAct::commitment: return commitment(call);
    case VramAct::forget_buffers: forget(call, Kind::buffer); return true;
    case VramAct::forget_textures: forget(call, Kind::texture); return true;
    case VramAct::forget_renderbuffers: forget(call, Kind::renderbuffer); return true;
    }
    return refuse();
}

uint64_t GlVramGuard::held() const
{
    AV_SCOPE("GlVramGuard::held");
    return books_->held();
}

uint64_t GlVramGuard::host_held() const
{
    AV_SCOPE("GlVramGuard::host_held");
    return books_->host_held();
}

uint32_t GlVramGuard::objects()
{
    AV_SCOPE("GlVramGuard::objects");
    return books_->objects();
}

bool GlVramGuard::invariants_hold()
{
    AV_SCOPE("GlVramGuard::invariants_hold");
    return (books_ == &own_ || own_.objects() == 0u) && books_->invariants_hold() && pending_.invariants_hold();
}

}
