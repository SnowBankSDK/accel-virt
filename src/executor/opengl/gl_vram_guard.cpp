#include "executor/opengl/gl_vram_guard.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/opengl/gl_buffer_bindings.hpp"
#include "executor/opengl/gl_error_queue.hpp"
#include "executor/opengl/gl_texture_shape.hpp"
#include "executor/opengl/gl_texture_targets.hpp"
#include "executor/byte_ledger.hpp"

namespace av {

namespace {

constexpr uint32_t gl_invalid_enum = 0x0500u;
constexpr uint32_t gl_out_of_memory = 0x0505u;
constexpr uint32_t gl_texture_2d = 0x0DE1u;
constexpr uint32_t gl_cube_face_first = 0x8515u, gl_cube_face_last = 0x851Au;
constexpr uint32_t gl_renderbuffer_binding = 0x8CA7u;
constexpr uint32_t whole_storage = 0xFFu;
constexpr uint32_t gl_texture_sparse = 0x91A6u;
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

uint32_t u32(uint64_t value)
{
    AV_SCOPE("u32");
    return static_cast<uint32_t>(value);
}

}

GlVramGuard::GlVramGuard(BlockSource &blocks, glproto::RealGl &gl, const GlBufferBindings &bindings, GlErrorQueue &errors,
                         GlTextureTargets &targets)
    : gl_(gl), bindings_(bindings), errors_(errors), targets_(targets), own_(blocks), books_(&own_), vram_(nullptr),
      host_(nullptr)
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

bool GlVramGuard::buffer_bytes(uint32_t name, uint64_t size, bool resident)
{
    AV_SCOPE("GlVramGuard::buffer_bytes");
    const uint64_t before = books_->row(Kind::host_buffer, name, 0u);
    if (!books_->charge(Kind::host_buffer, name, 0u, resident ? size : 0u)) return false;
    if (books_->charge(Kind::buffer, name, 0u, size)) return true;
    static_cast<void>(books_->charge(Kind::host_buffer, name, 0u, before));
    return false;
}

bool GlVramGuard::buffer_named(uint32_t name, uint64_t size, bool resident)
{
    AV_SCOPE("GlVramGuard::buffer_named");
    if (name == 0u || static_cast<int64_t>(size) < 0) return true;
    return buffer_bytes(name, size, resident) || refuse();
}

bool GlVramGuard::buffer_target(uint32_t target, uint64_t size, bool resident)
{
    AV_SCOPE("GlVramGuard::buffer_target");
    uint32_t buffer = 0u;
    if (bindings_.bound(target, buffer)) return buffer_named(buffer, size, resident);
    errors_.record(gl_invalid_enum);
    return false;
}

bool GlVramGuard::image(uint32_t target, uint32_t level, uint32_t format, uint64_t width, uint64_t height,
                        uint64_t depth, uint64_t samples)
{
    AV_SCOPE("GlVramGuard::image");
    const bool face = target >= gl_cube_face_first && target <= gl_cube_face_last;
    const uint32_t shaped = face ? gl_texture_2d : target;
    const GlTextureShape shape(shaped, format, 1, static_cast<int64_t>(samples), static_cast<int64_t>(width),
                               static_cast<int64_t>(height), static_cast<int64_t>(depth));
    if (!shape.valid()) return true;
    const uint32_t name = bound(face ? cube_binding : shape.binding());
    if (name == 0u || level >= GlTextureShape::most_levels) return true;
    uint64_t bytes = shape.least_bytes();
    if (bytes == UINT64_MAX)
        bytes = saturating_product(saturating_product(saturating_product(width, height), saturating_product(depth, samples)),
                                   unknown_texel_bytes);
    return books_->charge(Kind::texture, name, face ? level + 32u * (target - gl_cube_face_first + 1u) : level, bytes) ||
           refuse();
}

bool GlVramGuard::storage(uint32_t texture, uint32_t target, uint64_t levels, uint32_t format, uint64_t width,
                          uint64_t height, uint64_t depth, uint64_t samples)
{
    AV_SCOPE("GlVramGuard::storage");
    const GlTextureShape shape(target, format, static_cast<int64_t>(levels), static_cast<int64_t>(samples),
                               static_cast<int64_t>(width), static_cast<int64_t>(height), static_cast<int64_t>(depth));
    if (!shape.valid()) return true;
    const uint32_t name = texture != 0u ? texture : bound(shape.binding());
    if (name == 0u) return true;
    if (books_->sparse(name)) {
        const GlTextureShape texel(target, format, 1, 1, 1, 1, 1);
        uint64_t             texel_bytes = texel.valid() ? texel.least_bytes() : UINT64_MAX;
        if (texel_bytes == UINT64_MAX || texel_bytes == 0u) texel_bytes = unknown_texel_bytes;
        books_->size_texel(name, texel_bytes);
        return books_->charge(Kind::texture, name, whole_storage, 0u) || refuse();
    }
    uint64_t bytes = shape.least_bytes();
    if (bytes == UINT64_MAX)
        bytes = saturating_product(saturating_product(saturating_product(width, height), saturating_product(depth, samples)),
                                   unknown_texel_bytes);
    return books_->charge(Kind::texture, name, whole_storage, bytes) || refuse();
}

// A named texture is charged by the target the driver holds for it, so a cube map or an array made through
// glTextureStorage2D or glTextureStorage3D costs its faces and layers, not one flat image or a shrinking volume.
bool GlVramGuard::named_storage(uint32_t texture, uint64_t levels, uint32_t format, uint64_t width, uint64_t height,
                                uint64_t depth, uint64_t samples)
{
    AV_SCOPE("GlVramGuard::named_storage");
    if (texture == 0u) return true;
    return storage(texture, targets_.target_of(texture), levels, format, width, height, depth, samples);
}

bool GlVramGuard::compressed(uint32_t target, uint32_t level, int64_t bytes)
{
    AV_SCOPE("GlVramGuard::compressed");
    const GlTextureShape shape(target >= gl_cube_face_first && target <= gl_cube_face_last ? gl_texture_2d : target,
                               0u, 1, 1, 1, 1, 1);
    if (bytes <= 0 || !shape.tracked() || level >= GlTextureShape::most_levels) return true;
    const uint32_t name = bound(shape.binding());
    if (name == 0u) return true;
    return books_->charge(Kind::texture, name, level, static_cast<uint64_t>(bytes)) || refuse();
}

bool GlVramGuard::renderbuffer(uint32_t name, uint32_t format, uint64_t width, uint64_t height, uint64_t samples)
{
    AV_SCOPE("GlVramGuard::renderbuffer");
    const uint32_t target = name != 0u ? name : bound(gl_renderbuffer_binding);
    if (target == 0u) return true;
    const GlTextureShape shape(gl_texture_2d, format, 1, static_cast<int64_t>(samples != 0u ? samples : 1u),
                               static_cast<int64_t>(width), static_cast<int64_t>(height), 1);
    if (!shape.valid()) return true;
    uint64_t bytes = shape.least_bytes();
    if (bytes == UINT64_MAX)
        bytes = saturating_product(saturating_product(width, height), saturating_product(samples != 0u ? samples : 1u, unknown_texel_bytes));
    return books_->charge(Kind::renderbuffer, target, 0u, bytes) || refuse();
}

void GlVramGuard::sparse_parameter(uint32_t texture, uint32_t target, uint32_t pname, int64_t value)
{
    AV_SCOPE("GlVramGuard::sparse_parameter");
    if (pname != gl_texture_sparse) return;
    const GlTextureShape shape(target, 0u, 1, 1, 1, 1, 1);
    const uint32_t       name = texture != 0u ? texture : (shape.tracked() ? bound(shape.binding()) : 0u);
    if (name == 0u) return;
    if (value == 0) books_->make_dense(name);
    else books_->make_sparse(name, unknown_texel_bytes);
}

bool GlVramGuard::commitment(uint32_t texture, uint32_t target, uint32_t level, uint64_t width, uint64_t height,
                             uint64_t depth, bool commit)
{
    AV_SCOPE("GlVramGuard::commitment");
    const GlTextureShape shape(target, 0u, 1, 1, 1, 1, 1);
    const uint32_t       name = texture != 0u ? texture : (shape.tracked() ? bound(shape.binding()) : 0u);
    if (name == 0u || level >= GlTextureShape::most_levels) return true;
    uint64_t texel = 0u;
    if (!books_->texel_of(name, texel)) return true;
    if (static_cast<int64_t>(width) < 0 || static_cast<int64_t>(height) < 0 || static_cast<int64_t>(depth) < 0 ||
        static_cast<int64_t>(width) >= largest_region || static_cast<int64_t>(height) >= largest_region ||
        static_cast<int64_t>(depth) >= largest_region)
        return true;
    const uint64_t region = saturating_product(saturating_product(width, height), saturating_product(depth, texel));
    const uint64_t before = books_->row(Kind::commitment, name, level);
    uint64_t       after = 0u;
    if (commit) after = region > UINT64_MAX - before ? UINT64_MAX : before + region;
    else after = before > region ? before - region : 0u;
    return books_->charge(Kind::commitment, name, level, after) || refuse();
}

bool GlVramGuard::admit(uint32_t command, const uint64_t *a)
{
    AV_SCOPE("GlVramGuard::admit");
    if (vram_ == nullptr) return true;
    switch (command) {
    case glproto::kVram_glBufferData: return buffer_target(u32(a[0]), a[1], resident_usage(u32(a[0]), a[3]));
    case glproto::kVram_glBufferStorage: return buffer_target(u32(a[0]), a[1], resident_storage(u32(a[0]), a[3]));
    case glproto::kVram_glNamedBufferData:
    case glproto::kVram_glNamedBufferDataEXT: return buffer_named(u32(a[0]), a[1], resident_usage(0u, a[3]));
    case glproto::kVram_glNamedBufferStorage:
    case glproto::kVram_glNamedBufferStorageEXT: return buffer_named(u32(a[0]), a[1], resident_storage(0u, a[3]));
    case glproto::kVram_glTexImage1D: return image(u32(a[0]), u32(a[1]), u32(a[2]), a[3], 1u, 1u, 1u);
    case glproto::kVram_glTexImage2D: return image(u32(a[0]), u32(a[1]), u32(a[2]), a[3], a[4], 1u, 1u);
    case glproto::kVram_glTexImage3D: return image(u32(a[0]), u32(a[1]), u32(a[2]), a[3], a[4], a[5], 1u);
    case glproto::kVram_glTexImage2DMultisample: return image(u32(a[0]), 0u, u32(a[2]), a[3], a[4], 1u, a[1]);
    case glproto::kVram_glTexImage3DMultisample: return image(u32(a[0]), 0u, u32(a[2]), a[3], a[4], a[5], a[1]);
    case glproto::kVram_glCompressedTexImage1D: return compressed(u32(a[0]), u32(a[1]), static_cast<int64_t>(a[5]));
    case glproto::kVram_glCompressedTexImage2D: return compressed(u32(a[0]), u32(a[1]), static_cast<int64_t>(a[6]));
    case glproto::kVram_glCompressedTexImage3D: return compressed(u32(a[0]), u32(a[1]), static_cast<int64_t>(a[7]));
    case glproto::kVram_glTexStorage1D: return storage(0u, u32(a[0]), a[1], u32(a[2]), a[3], 1u, 1u, 1u);
    case glproto::kVram_glTexStorage2D: return storage(0u, u32(a[0]), a[1], u32(a[2]), a[3], a[4], 1u, 1u);
    case glproto::kVram_glTexStorage3D: return storage(0u, u32(a[0]), a[1], u32(a[2]), a[3], a[4], a[5], 1u);
    case glproto::kVram_glTexStorage2DMultisample: return storage(0u, u32(a[0]), 1u, u32(a[2]), a[3], a[4], 1u, a[1]);
    case glproto::kVram_glTexStorage3DMultisample: return storage(0u, u32(a[0]), 1u, u32(a[2]), a[3], a[4], a[5], a[1]);
    case glproto::kVram_glTextureStorage1D: return named_storage(u32(a[0]), a[1], u32(a[2]), a[3], 1u, 1u, 1u);
    case glproto::kVram_glTextureStorage2D: return named_storage(u32(a[0]), a[1], u32(a[2]), a[3], a[4], 1u, 1u);
    case glproto::kVram_glTextureStorage3D: return named_storage(u32(a[0]), a[1], u32(a[2]), a[3], a[4], a[5], 1u);
    case glproto::kVram_glTextureStorage2DMultisample:
        return named_storage(u32(a[0]), 1u, u32(a[2]), a[3], a[4], 1u, a[1]);
    case glproto::kVram_glTextureStorage3DMultisample:
        return named_storage(u32(a[0]), 1u, u32(a[2]), a[3], a[4], a[5], a[1]);
    case glproto::kVram_glRenderbufferStorage: return renderbuffer(0u, u32(a[1]), a[2], a[3], 1u);
    case glproto::kVram_glRenderbufferStorageMultisample: return renderbuffer(0u, u32(a[2]), a[3], a[4], a[1]);
    case glproto::kVram_glNamedRenderbufferStorage: return renderbuffer(u32(a[0]), u32(a[1]), a[2], a[3], 1u);
    case glproto::kVram_glNamedRenderbufferStorageMultisample:
        return renderbuffer(u32(a[0]), u32(a[2]), a[3], a[4], a[1]);
    case glproto::kVram_glTexParameteri:
        sparse_parameter(0u, u32(a[0]), u32(a[1]), static_cast<int32_t>(a[2]));
        return true;
    case glproto::kVram_glTextureParameteri:
        sparse_parameter(u32(a[0]), 0u, u32(a[1]), static_cast<int32_t>(a[2]));
        return true;
    case glproto::kVram_glTexParameteriv:
    case glproto::kVram_glTextureParameteriv:
        if (a[2] != 0u) {
            const bool    direct = command == glproto::kVram_glTexParameteriv;
            const int32_t value = *reinterpret_cast<const int32_t *>(static_cast<uintptr_t>(a[2]));
            sparse_parameter(direct ? 0u : u32(a[0]), direct ? u32(a[0]) : 0u, u32(a[1]), value);
        }
        return true;
    case glproto::kVram_glTexPageCommitmentARB:
        return commitment(0u, u32(a[0]), u32(a[1]), a[5], a[6], a[7], a[8] != 0u);
    case glproto::kVram_glTexturePageCommitmentEXT:
        return commitment(u32(a[0]), 0x0DE1u, u32(a[1]), a[5], a[6], a[7], a[8] != 0u);
    case glproto::kVram_glDeleteBuffers:
        books_->forget(Kind::buffer, a[0], reinterpret_cast<const uint32_t *>(static_cast<uintptr_t>(a[1])));
        return true;
    case glproto::kVram_glDeleteTextures:
        books_->forget(Kind::texture, a[0], reinterpret_cast<const uint32_t *>(static_cast<uintptr_t>(a[1])));
        return true;
    case glproto::kVram_glDeleteRenderbuffers:
        books_->forget(Kind::renderbuffer, a[0], reinterpret_cast<const uint32_t *>(static_cast<uintptr_t>(a[1])));
        return true;
    default: return true;
    }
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
    return (books_ == &own_ || own_.objects() == 0u) && books_->invariants_hold();
}

}
