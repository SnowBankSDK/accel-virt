#include "icd/d3d/d3d9_state_set_type.hpp"

#include "core/trace/function_scope.hpp"
#include "icd/d3d/d3d9_state_entry.hpp"

namespace av::d3d {

namespace {

constexpr uint32_t all_states = 1u;
constexpr uint32_t pixel_states = 2u;
constexpr uint32_t vertex_states = 3u;
constexpr uint32_t stage_vertex = 0u;
constexpr uint32_t stage_pixel = 1u;
constexpr uint32_t pixel_samplers = 16u;
constexpr uint32_t first_vertex_sampler = 256u;
constexpr uint32_t dmap_offset = 31u;

// D3DRENDERSTATETYPE values.
constexpr uint8_t pixel_render[] = {
    7u, 8u, 9u, 14u, 15u, 16u, 19u, 20u, 23u, 24u, 25u, 26u, 27u, 36u, 37u, 38u, 52u, 53u, 54u, 55u, 56u, 57u, 58u,
    59u, 60u, 128u, 129u, 130u, 131u, 132u, 133u, 134u, 135u, 168u, 171u, 174u, 175u, 176u, 185u, 186u, 187u,
    188u, 189u, 190u, 191u, 192u, 193u, 194u, 195u, 198u, 199u, 200u, 201u, 202u, 203u, 204u, 205u, 206u, 207u,
    208u, 209u};
constexpr uint8_t vertex_render[] = {
    9u, 22u, 28u, 29u, 34u, 35u, 36u, 37u, 38u, 48u, 136u, 137u, 139u, 140u, 141u, 142u, 143u, 145u, 146u, 147u,
    148u, 151u, 152u, 154u, 155u, 156u, 157u, 158u, 159u, 160u, 161u, 162u, 163u, 166u, 167u, 170u, 172u, 173u,
    178u, 179u, 180u, 181u, 182u, 183u, 184u};

}

D3d9StateSetType::D3d9StateSetType(uint32_t type) : type_(type)
{
    AV_SCOPE("D3d9StateSetType::D3d9StateSetType");
}

bool D3d9StateSetType::known() const
{
    AV_SCOPE("D3d9StateSetType::known");
    return type_ == all_states || type_ == pixel_states || type_ == vertex_states;
}

bool D3d9StateSetType::holds(const D3d9StateEntry &entry) const
{
    AV_SCOPE("D3d9StateSetType::holds");
    if (type_ == all_states) return entry.kind() != D3d9StateEntry::Kind::none;
    if (type_ == pixel_states) return pixel(entry);
    return type_ == vertex_states && vertex(entry);
}

bool D3d9StateSetType::pixel(const D3d9StateEntry &entry) const
{
    AV_SCOPE("D3d9StateSetType::pixel");
    using Kind = D3d9StateEntry::Kind;
    switch (entry.kind()) {
    case Kind::render: return listed(pixel_render, sizeof(pixel_render), entry.a());
    case Kind::stage: return entry.a() < pixel_samplers && entry.b() != dmap_offset;
    case Kind::pixel_shader: return true;
    case Kind::constant_f:
    case Kind::constant_i:
    case Kind::constant_b: return entry.a() == stage_pixel;
    default: return false;
    }
}

bool D3d9StateSetType::vertex(const D3d9StateEntry &entry) const
{
    AV_SCOPE("D3d9StateSetType::vertex");
    using Kind = D3d9StateEntry::Kind;
    switch (entry.kind()) {
    case Kind::render: return listed(vertex_render, sizeof(vertex_render), entry.a());
    case Kind::stage: return entry.a() >= first_vertex_sampler && entry.b() == dmap_offset;
    case Kind::vertex_shader:
    case Kind::declaration: return true;
    case Kind::constant_f:
    case Kind::constant_i:
    case Kind::constant_b: return entry.a() == stage_vertex;
    default: return false;
    }
}

bool D3d9StateSetType::listed(const uint8_t *states, uint32_t count, uint32_t state) const
{
    AV_SCOPE("D3d9StateSetType::listed");
    for (uint32_t index = 0u; index < count; index++)
        if (states[index] == state) return true;
    return false;
}

}
