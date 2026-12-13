#include "executor/shim/paired_columns.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/shim/d3d_headers.hpp"

namespace av {

namespace {

constexpr GUID     pair_tag = {0x5d0e83b1, 0x92c4, 0x4f6a, {0xb3, 0x17, 0x6e, 0x09, 0xa4, 0xd2, 0x8c, 0x51}};
constexpr uint32_t a_pair = 2u;

}

PairedColumns::PairedColumns(ID3D11Resource *texture) : texture_(texture), columns_a_texel_(1u)
{
    AV_SCOPE("PairedColumns::PairedColumns");
    UINT     size = sizeof columns_a_texel_;
    uint32_t read = 0u;
    if (texture != nullptr && SUCCEEDED(texture->GetPrivateData(pair_tag, &size, &read)) && size == sizeof read &&
        read == a_pair)
        columns_a_texel_ = read;
}

bool PairedColumns::pair()
{
    AV_SCOPE("PairedColumns::pair");
    if (texture_ == nullptr || FAILED(texture_->SetPrivateData(pair_tag, sizeof a_pair, &a_pair))) return false;
    columns_a_texel_ = a_pair;
    return true;
}

uint32_t PairedColumns::column(uint32_t guest_column) const
{
    AV_SCOPE("PairedColumns::column");
    return guest_column / columns_a_texel_;
}

}
