#include "executor/d3d/d3d11_view_ranges.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::D3d11ViewRanges;
using ViewDesc = av::d3dproto::ViewDesc;

namespace {

template <typename Interface, D3D11_RESOURCE_DIMENSION Dimension, typename Desc> class Scripted final : public Interface {
public:
    explicit Scripted(const Desc &described) : desc(described) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **object) override
    {
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE   AddRef() override { return 1u; }
    ULONG STDMETHODCALLTYPE   Release() override { return 1u; }
    void STDMETHODCALLTYPE    GetDevice(ID3D11Device **device) override { *device = nullptr; }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT *, void *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown *) override { return E_NOTIMPL; }
    void STDMETHODCALLTYPE    GetType(D3D11_RESOURCE_DIMENSION *type) override { *type = Dimension; }
    void STDMETHODCALLTYPE    SetEvictionPriority(UINT) override {}
    UINT STDMETHODCALLTYPE    GetEvictionPriority() override { return 0u; }
    void STDMETHODCALLTYPE    GetDesc(Desc *out) override { *out = desc; }

    Desc desc;
};

using Buffer = Scripted<ID3D11Buffer, D3D11_RESOURCE_DIMENSION_BUFFER, D3D11_BUFFER_DESC>;
using Texture2d = Scripted<ID3D11Texture2D, D3D11_RESOURCE_DIMENSION_TEXTURE2D, D3D11_TEXTURE2D_DESC>;
using Texture3d = Scripted<ID3D11Texture3D, D3D11_RESOURCE_DIMENSION_TEXTURE3D, D3D11_TEXTURE3D_DESC>;

constexpr std::uint32_t every = 0xFFFFFFFFu;
constexpr std::uint32_t format_unknown = 0u;
constexpr std::uint32_t format_r32_typeless = 39u;
constexpr std::uint32_t format_r8g8b8a8 = 28u;
constexpr std::uint32_t buffer_bytes = 4096u;
constexpr std::uint32_t structure_bytes = 16u;

ViewDesc view(std::uint32_t dimension, std::uint32_t format, std::uint32_t a0 = 0u, std::uint32_t a1 = 0u,
              std::uint32_t a2 = 0u, std::uint32_t a3 = 0u, std::uint32_t flags = 0u)
{
    ViewDesc desc = {};
    desc.format = format;
    desc.dimension = dimension;
    desc.flags = flags;
    desc.args[0] = a0;
    desc.args[1] = a1;
    desc.args[2] = a2;
    desc.args[3] = a3;
    return desc;
}

Buffer structured()
{
    D3D11_BUFFER_DESC desc = {};
    desc.ByteWidth = buffer_bytes;
    desc.StructureByteStride = structure_bytes;
    return Buffer(desc);
}

Texture2d array_of_six()
{
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = 64u;
    desc.Height = 64u;
    desc.MipLevels = 4u;
    desc.ArraySize = 6u;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1u;
    return Texture2d(desc);
}

}

TEST(d3d11_view_ranges, a_buffer_view_names_only_whole_elements_inside_the_buffer)
{ Buffer buffer = structured();
  const D3d11ViewRanges ranges(buffer);
  CHECK(ranges.admits_shader_resource(view(1u, format_unknown, buffer_bytes / structure_bytes - 1u, 1u)));
  CHECK(ranges.admits_shader_resource(view(1u, format_r8g8b8a8, 0u, buffer_bytes / 4u)));
  CHECK(ranges.admits_shader_resource(view(11u, format_r32_typeless, 1023u, 1u, 0u, 0u, 1u)));
  CHECK(ranges.admits_unordered_access(view(1u, format_unknown, 0u, buffer_bytes / structure_bytes)));
  CHECK(ranges.admits_render_target(view(1u, format_r8g8b8a8, 1023u, 1u)));
  CHECK(!ranges.admits_shader_resource(view(1u, format_unknown, buffer_bytes / structure_bytes, 1u)));
  CHECK(!ranges.admits_shader_resource(view(1u, format_r8g8b8a8, 1u, buffer_bytes / 4u)));
  CHECK(!ranges.admits_shader_resource(view(11u, format_r32_typeless, 1024u, 1u, 0u, 0u, 1u)));
  CHECK(!ranges.admits_shader_resource(view(1u, format_unknown, 0x10000000u, 16u)));
  CHECK(!ranges.admits_shader_resource(view(1u, format_unknown, 1u, every)));
  CHECK(!ranges.admits_unordered_access(view(1u, format_unknown, every, 2u)));
  CHECK(!ranges.admits_render_target(view(1u, format_r8g8b8a8, 1024u, 1u)));
  CHECK(!ranges.admits_shader_resource(view(4u, format_r8g8b8a8, 0u, 1u)));
  CHECK(!ranges.admits_depth_stencil(view(3u, format_r8g8b8a8, 0u)));
  D3D11_BUFFER_DESC plain = {};
  plain.ByteWidth = buffer_bytes;
  Buffer unstructured(plain);
  CHECK(!D3d11ViewRanges(unstructured).admits_shader_resource(view(1u, format_unknown, 0u, 1u))); }

TEST(d3d11_view_ranges, a_texture_view_names_only_the_mips_and_slices_its_texture_has)
{ Texture2d texture = array_of_six();
  const D3d11ViewRanges ranges(texture);
  CHECK(ranges.admits_shader_resource(view(4u, format_r8g8b8a8, 3u, 1u)));
  CHECK(ranges.admits_shader_resource(view(5u, format_r8g8b8a8, 0u, every, 2u, every)));
  CHECK(ranges.admits_shader_resource(view(9u, format_r8g8b8a8, 0u, every)));
  CHECK(ranges.admits_shader_resource(view(10u, format_r8g8b8a8, 0u, 1u, 0u, 1u)));
  CHECK(ranges.admits_render_target(view(5u, format_r8g8b8a8, 3u, 5u, 1u)));
  CHECK(ranges.admits_depth_stencil(view(4u, format_r8g8b8a8, 3u, 0u, 6u)));
  CHECK(ranges.admits_unordered_access(view(4u, format_r8g8b8a8, 3u)));
  CHECK(!ranges.admits_shader_resource(view(4u, format_r8g8b8a8, 5u, every)));
  CHECK(!ranges.admits_shader_resource(view(4u, format_r8g8b8a8, 1u, 4u)));
  CHECK(!ranges.admits_shader_resource(view(4u, format_r8g8b8a8, 0u, 0u)));
  CHECK(!ranges.admits_shader_resource(view(5u, format_r8g8b8a8, 0u, 1u, 6u, 1u)));
  CHECK(!ranges.admits_shader_resource(view(5u, format_r8g8b8a8, 0u, 1u, 5u, 2u)));
  CHECK(!ranges.admits_shader_resource(view(10u, format_r8g8b8a8, 0u, 1u, 0u, 2u)));
  CHECK(!ranges.admits_shader_resource(view(8u, format_r8g8b8a8, 0u, 1u)));
  CHECK(!ranges.admits_shader_resource(view(1u, format_r8g8b8a8, 0u, 1u)));
  CHECK(!ranges.admits_shader_resource(view(12u, format_r8g8b8a8, 0u, 1u)));
  CHECK(!ranges.admits_shader_resource(view(0u, format_r8g8b8a8, 0u, 1u)));
  CHECK(!ranges.admits_render_target(view(4u, format_r8g8b8a8, 4u)));
  CHECK(!ranges.admits_render_target(view(5u, format_r8g8b8a8, 0u, 0xFFFFFFFFu, 2u)));
  CHECK(!ranges.admits_render_target(view(9u, format_r8g8b8a8, 0u)));
  CHECK(!ranges.admits_depth_stencil(view(3u, format_r8g8b8a8, 4u)));
  CHECK(!ranges.admits_depth_stencil(view(4u, format_r8g8b8a8, 0u, 3u, 4u)));
  CHECK(!ranges.admits_depth_stencil(view(7u, format_r8g8b8a8, 0u)));
  CHECK(!ranges.admits_unordered_access(view(4u, format_r8g8b8a8, 4u)));
  CHECK(!ranges.admits_unordered_access(view(6u, format_r8g8b8a8, 0u)));
  CHECK(!ranges.admits_unordered_access(view(9u, format_r8g8b8a8, 0u))); }

TEST(d3d11_view_ranges, a_volume_view_names_depth_slices_of_its_mip)
{ D3D11_TEXTURE3D_DESC desc = {};
  desc.Width = 16u;
  desc.Height = 16u;
  desc.Depth = 8u;
  desc.MipLevels = 4u;
  Texture3d volume(desc);
  const D3d11ViewRanges ranges(volume);
  CHECK(ranges.admits_shader_resource(view(8u, format_r8g8b8a8, 1u, every)));
  CHECK(ranges.admits_render_target(view(8u, format_r8g8b8a8, 1u, 0u, 4u)));
  CHECK(ranges.admits_unordered_access(view(8u, format_r8g8b8a8, 3u, 0u, every)));
  CHECK(!ranges.admits_render_target(view(8u, format_r8g8b8a8, 1u, 0u, 5u)));
  CHECK(!ranges.admits_render_target(view(8u, format_r8g8b8a8, 1u, 4u, 1u)));
  CHECK(!ranges.admits_unordered_access(view(8u, format_r8g8b8a8, 3u, 1u, 1u)));
  CHECK(!ranges.admits_shader_resource(view(4u, format_r8g8b8a8, 0u, 1u)));
  CHECK(!ranges.admits_shader_resource(view(8u, format_r8g8b8a8, 4u, 1u))); }
