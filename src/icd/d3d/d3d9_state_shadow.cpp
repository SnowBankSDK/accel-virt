#include "icd/d3d/d3d9_state_shadow.hpp"

#include "core/trace/function_scope.hpp"
#include "icd/d3d/d3d9_state_block.hpp"
#include "icd/d3d/d3d9_state_set_type.hpp"

namespace av::d3d {

namespace {

constexpr uint32_t pixel_samplers = 16u;
constexpr uint32_t first_vertex_sampler = 256u;
constexpr uint32_t last_vertex_sampler = 260u;
constexpr uint32_t stage_pixel = 1u;

}

D3d9StateShadow::D3d9StateShadow()
    : render_{}, stage_{}, texture_{}, vertex_shader_{}, pixel_shader_{}, declaration_{}, constant_f_{},
      constant_i_{}, constant_b_{}, stream_{}, indices_{}, viewport_{}, z_range_{}, scissor_{}, clip_plane_{}
{
    AV_SCOPE("D3d9StateShadow::D3d9StateShadow");
}

uint32_t D3d9StateShadow::stage_index(uint32_t stage) const
{
    AV_SCOPE("D3d9StateShadow::stage_index");
    if (stage < pixel_samplers) return stage;
    if (stage >= first_vertex_sampler && stage <= last_vertex_sampler) return pixel_samplers + stage - first_vertex_sampler;
    return stages;
}

const D3d9StateShadow::Slot *D3d9StateShadow::slot(const D3d9StateEntry &entry) const
{
    AV_SCOPE("D3d9StateShadow::slot");
    const uint32_t a = entry.a();
    const uint32_t b = entry.b();
    const bool     shader_stage = a <= stage_pixel;
    switch (entry.kind()) {
    case D3d9StateEntry::Kind::render: return a < render_states ? &render_[a] : nullptr;
    case D3d9StateEntry::Kind::stage:
        return stage_index(a) < stages && b < stage_states ? &stage_[stage_index(a) * stage_states + b] : nullptr;
    case D3d9StateEntry::Kind::texture: return stage_index(a) < stages ? &texture_[stage_index(a)] : nullptr;
    case D3d9StateEntry::Kind::vertex_shader: return &vertex_shader_;
    case D3d9StateEntry::Kind::pixel_shader: return &pixel_shader_;
    case D3d9StateEntry::Kind::declaration: return &declaration_;
    case D3d9StateEntry::Kind::constant_f:
        return shader_stage && b < float_registers ? &constant_f_[a * float_registers + b] : nullptr;
    case D3d9StateEntry::Kind::constant_i:
        return shader_stage && b < integer_registers ? &constant_i_[a * integer_registers + b] : nullptr;
    case D3d9StateEntry::Kind::constant_b:
        return shader_stage && b < boolean_registers ? &constant_b_[a * boolean_registers + b] : nullptr;
    case D3d9StateEntry::Kind::stream: return a < streams ? &stream_[a] : nullptr;
    case D3d9StateEntry::Kind::indices: return &indices_;
    case D3d9StateEntry::Kind::viewport: return &viewport_;
    case D3d9StateEntry::Kind::z_range: return &z_range_;
    case D3d9StateEntry::Kind::scissor: return &scissor_;
    case D3d9StateEntry::Kind::clip_plane: return a < clip_planes ? &clip_plane_[a] : nullptr;
    case D3d9StateEntry::Kind::none: break;
    }
    return nullptr;
}

D3d9StateShadow::Slot *D3d9StateShadow::slot(const D3d9StateEntry &entry)
{
    AV_SCOPE("D3d9StateShadow::slot");
    return const_cast<Slot *>(static_cast<const D3d9StateShadow *>(this)->slot(entry));
}

bool D3d9StateShadow::set(const D3d9StateEntry &entry)
{
    AV_SCOPE("D3d9StateShadow::set");
    Slot *const kept = slot(entry);
    if (kept == nullptr) return false;
    for (uint32_t index = 0u; index < D3d9StateEntry::value_words; index++) kept->value_[index] = entry.value()[index];
    kept->known_ = true;
    return true;
}

bool D3d9StateShadow::current(const D3d9StateEntry &entry, D3d9StateEntry &value) const
{
    AV_SCOPE("D3d9StateShadow::current");
    const Slot *const kept = slot(entry);
    if (kept == nullptr || !kept->known_) return false;
    value = D3d9StateEntry(entry.kind(), entry.a(), entry.b(), kept->value_, D3d9StateEntry::value_words);
    return true;
}


uint32_t D3d9StateShadow::stage_number(uint32_t index) const
{
    AV_SCOPE("D3d9StateShadow::stage_number");
    return index < pixel_samplers ? index : first_vertex_sampler + index - pixel_samplers;
}

// The block captures every state of its type the device has been given; a state never set is left to its default.
Status D3d9StateShadow::capture_into(D3d9StateBlock &block, const D3d9StateSetType &type) const
{
    AV_SCOPE("D3d9StateShadow::capture_into");
    using Kind = D3d9StateEntry::Kind;
    for (uint32_t state = 0u; state < render_states; state++)
        if (offer(block, type, Kind::render, state, 0u) != Status::ok) return Status::no_memory;
    if (offer_stages(block, type) != Status::ok || offer_constants(block, type) != Status::ok) return Status::no_memory;
    const Kind singles[] = {Kind::vertex_shader, Kind::pixel_shader, Kind::declaration, Kind::indices,
                            Kind::viewport,      Kind::z_range,      Kind::scissor};
    for (const Kind single : singles)
        if (offer(block, type, single, 0u, 0u) != Status::ok) return Status::no_memory;
    for (uint32_t stream = 0u; stream < streams; stream++)
        if (offer(block, type, Kind::stream, stream, 0u) != Status::ok) return Status::no_memory;
    for (uint32_t plane = 0u; plane < clip_planes; plane++)
        if (offer(block, type, Kind::clip_plane, plane, 0u) != Status::ok) return Status::no_memory;
    return Status::ok;
}

Status D3d9StateShadow::offer_stages(D3d9StateBlock &block, const D3d9StateSetType &type) const
{
    AV_SCOPE("D3d9StateShadow::offer_stages");
    for (uint32_t index = 0u; index < stages; index++) {
        const uint32_t stage = stage_number(index);
        if (offer(block, type, D3d9StateEntry::Kind::texture, stage, 0u) != Status::ok) return Status::no_memory;
        for (uint32_t state = 0u; state < stage_states; state++)
            if (offer(block, type, D3d9StateEntry::Kind::stage, stage, state) != Status::ok) return Status::no_memory;
    }
    return Status::ok;
}

Status D3d9StateShadow::offer_constants(D3d9StateBlock &block, const D3d9StateSetType &type) const
{
    AV_SCOPE("D3d9StateShadow::offer_constants");
    using Kind = D3d9StateEntry::Kind;
    for (uint32_t stage = 0u; stage <= stage_pixel; stage++) {
        for (uint32_t reg = 0u; reg < float_registers; reg++)
            if (offer(block, type, Kind::constant_f, stage, reg) != Status::ok) return Status::no_memory;
        for (uint32_t reg = 0u; reg < integer_registers; reg++)
            if (offer(block, type, Kind::constant_i, stage, reg) != Status::ok) return Status::no_memory;
        for (uint32_t reg = 0u; reg < boolean_registers; reg++)
            if (offer(block, type, Kind::constant_b, stage, reg) != Status::ok) return Status::no_memory;
    }
    return Status::ok;
}

Status D3d9StateShadow::offer(D3d9StateBlock &block, const D3d9StateSetType &type, D3d9StateEntry::Kind kind,
                              uint32_t a, uint32_t b) const
{
    AV_SCOPE("D3d9StateShadow::offer");
    const D3d9StateEntry named(kind, a, b, nullptr, 0u);
    D3d9StateEntry       value;
    if (!type.holds(named) || !current(named, value)) return Status::ok;
    return block.record(value);
}

}
