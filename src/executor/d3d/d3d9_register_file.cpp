#include "executor/d3d/d3d9_register_file.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr uint32_t type_shift = 16u;
constexpr uint32_t vertex_type = 0xfffeu;
constexpr uint32_t major_shift = 8u;
constexpr uint32_t byte_mask = 0xffu;
constexpr uint32_t extended_minor = 1u;
constexpr uint32_t multiple_texture_minor = 4u;
constexpr uint32_t file_types = 20u;

enum Model : uint32_t { vs_1, vs_2, vs_2_x, vs_3, ps_1, ps_1_4, ps_2, ps_2_x, ps_3, models };

// Columns are the register types: r, v, c, a or t, oPos/oFog/oPts, oD, oT or o, i, oC, oDepth, s, the three upper
// constant banks (software vertex processing only, which the host never creates), b, aL, half temps, vPos/vFace,
// l and p. Constant counts are DXVK's caps (MaxFloatConstantsVS, MaxSM1/2/3FloatConstantsPS, MaxOtherConstants);
// temps of every model 2 shader are D3DVS20_MAX_NUMTEMPS and D3DPS20_MAX_NUMTEMPS, which DXVK reports: the shader
// Direct3D 9 writes for the fixed-function pipeline is a 2_0 one that uses as many as the device reports (r12 for
// indexed vertex blending), and DXVK's converter takes a temp of any number.
constexpr uint16_t file_counts[models][file_types] = {
    {12u, 16u, 256u, 1u, 3u, 2u, 8u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u},
    {32u, 16u, 256u, 1u, 3u, 2u, 8u, 16u, 0u, 0u, 0u, 0u, 0u, 0u, 16u, 1u, 0u, 0u, 16u, 0u},
    {32u, 16u, 256u, 1u, 3u, 2u, 8u, 16u, 0u, 0u, 0u, 0u, 0u, 0u, 16u, 1u, 0u, 0u, 16u, 1u},
    {32u, 16u, 256u, 1u, 0u, 0u, 12u, 16u, 0u, 0u, 4u, 0u, 0u, 0u, 16u, 1u, 0u, 0u, 2048u, 1u},
    {2u, 2u, 8u, 4u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u},
    {6u, 2u, 8u, 6u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u},
    {32u, 2u, 32u, 8u, 0u, 0u, 0u, 0u, 4u, 1u, 16u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u},
    {32u, 2u, 32u, 8u, 0u, 0u, 0u, 16u, 4u, 1u, 16u, 0u, 0u, 0u, 16u, 0u, 0u, 0u, 16u, 1u},
    {32u, 10u, 224u, 0u, 0u, 0u, 0u, 16u, 4u, 1u, 16u, 0u, 0u, 0u, 16u, 1u, 0u, 2u, 2048u, 1u},
};

}

// A version the walk does not know has no registers at all.
D3d9RegisterFile::D3d9RegisterFile(uint32_t version) : counts_{}
{
    AV_SCOPE("D3d9RegisterFile::D3d9RegisterFile");
    const bool     vertex = version >> type_shift == vertex_type;
    const uint32_t major = version >> major_shift & byte_mask;
    const uint32_t minor = version & byte_mask;
    Model          model = models;
    if (major == 1u) model = vertex ? vs_1 : minor < multiple_texture_minor ? ps_1 : ps_1_4;
    if (major == 2u) model = vertex ? (minor == extended_minor ? vs_2_x : vs_2) : minor == extended_minor ? ps_2_x : ps_2;
    if (major == 3u) model = vertex ? vs_3 : ps_3;
    if (model == models) return;
    for (uint32_t type = 0u; type < file_types; type++) counts_[type] = file_counts[model][type];
}

bool D3d9RegisterFile::holds(uint32_t type, uint32_t index) const
{
    AV_SCOPE("D3d9RegisterFile::holds");
    return type < types && index < counts_[type];
}

}
