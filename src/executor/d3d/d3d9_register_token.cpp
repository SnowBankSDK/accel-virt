#include "executor/d3d/d3d9_register_token.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr uint32_t parameter_bit = 31u;
constexpr uint32_t relative_bit = 13u;
constexpr uint32_t index_mask = 0x7ffu;
constexpr uint32_t low_type_shift = 28u;
constexpr uint32_t low_type_mask = 0x7u;
constexpr uint32_t high_type_shift = 11u;
constexpr uint32_t high_type_mask = 0x3u;
constexpr uint32_t high_type_place = 3u;
constexpr uint32_t modifier_shift = 24u;
constexpr uint32_t modifier_mask = 0xfu;

}

D3d9RegisterToken::D3d9RegisterToken(uint32_t token) : token_(token)
{
    AV_SCOPE("D3d9RegisterToken::D3d9RegisterToken");
}

bool D3d9RegisterToken::parameter() const
{
    AV_SCOPE("D3d9RegisterToken::parameter");
    return (token_ >> parameter_bit) != 0u;
}

// The type's two high bits sit at 11 and 12, its three low bits at 28 to 30.
uint32_t D3d9RegisterToken::type() const
{
    AV_SCOPE("D3d9RegisterToken::type");
    return (token_ >> high_type_shift & high_type_mask) << high_type_place | (token_ >> low_type_shift & low_type_mask);
}

uint32_t D3d9RegisterToken::index() const
{
    AV_SCOPE("D3d9RegisterToken::index");
    return token_ & index_mask;
}

bool D3d9RegisterToken::relative() const
{
    AV_SCOPE("D3d9RegisterToken::relative");
    return (token_ >> relative_bit & 1u) != 0u;
}

uint32_t D3d9RegisterToken::modifier() const
{
    AV_SCOPE("D3d9RegisterToken::modifier");
    return token_ >> modifier_shift & modifier_mask;
}

}
