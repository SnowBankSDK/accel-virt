#include "executor/shim/d3d12_graphics_stream.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

using av::D3d12GraphicsStream;

namespace {

struct Expected {
    int         type;
    std::size_t offset;
    std::size_t bytes;
};

#define AV_SUBOBJECT_AT(member, tag) \
    Expected{tag, offsetof(D3d12GraphicsStream, member), sizeof(D3d12GraphicsStream::member)}

// The tags are the D3D12_PIPELINE_STATE_SUBOBJECT_TYPE values of the D3D12 headers newer than the ones built here.
const Expected expected[] = {
    AV_SUBOBJECT_AT(root, 0),           AV_SUBOBJECT_AT(vs, 1),           AV_SUBOBJECT_AT(ps, 2),
    AV_SUBOBJECT_AT(ds, 3),             AV_SUBOBJECT_AT(hs, 4),           AV_SUBOBJECT_AT(gs, 5),
    AV_SUBOBJECT_AT(as, 24),            AV_SUBOBJECT_AT(ms, 25),          AV_SUBOBJECT_AT(stream_output, 7),
    AV_SUBOBJECT_AT(blend, 8),          AV_SUBOBJECT_AT(sample_mask, 9),  AV_SUBOBJECT_AT(rasterizer, 28),
    AV_SUBOBJECT_AT(depth_stencil, 26), AV_SUBOBJECT_AT(input_layout, 12), AV_SUBOBJECT_AT(strip_cut, 13),
    AV_SUBOBJECT_AT(topology, 14),      AV_SUBOBJECT_AT(targets, 15),     AV_SUBOBJECT_AT(depth_format, 16),
    AV_SUBOBJECT_AT(samples, 17),       AV_SUBOBJECT_AT(node_mask, 18),   AV_SUBOBJECT_AT(flags, 20),
    AV_SUBOBJECT_AT(view_instancing, 22), AV_SUBOBJECT_AT(cached, 19),
};

#undef AV_SUBOBJECT_AT

std::size_t pointer_aligned(std::size_t bytes)
{
    return (bytes + sizeof(void *) - 1u) & ~(sizeof(void *) - 1u);
}

}

TEST(d3d12_graphics_stream, a_fresh_stream_tags_every_subobject_with_its_d3d12_type)
{ const D3d12GraphicsStream stream;
  const auto *const bytes = reinterpret_cast<const std::uint8_t *>(&stream);
  for (const Expected &each : expected) {
      int tag = -1;
      std::memcpy(&tag, bytes + each.offset, sizeof tag);
      CHECK_EQ(tag, each.type);
  } }

TEST(d3d12_graphics_stream, a_runtime_walking_the_stream_finds_each_subobject_right_after_the_last_and_nothing_past_the_end)
{ std::size_t walked = 0u;
  for (const Expected &each : expected) {
      CHECK_EQ(each.offset, walked);
      CHECK_EQ(each.offset % sizeof(void *), 0u);
      walked = pointer_aligned(each.offset + each.bytes);
  }
  CHECK_EQ(walked, sizeof(D3d12GraphicsStream)); }

TEST(d3d12_graphics_stream, a_fresh_stream_holds_no_shader_root_or_cached_blob)
{ const D3d12GraphicsStream stream;
  CHECK(stream.root.value == nullptr);
  CHECK(stream.vs.value.pShaderBytecode == nullptr);
  CHECK_EQ(stream.ms.value.BytecodeLength, 0u);
  CHECK_EQ(stream.input_layout.value.NumElements, 0u);
  CHECK_EQ(stream.cached.value.CachedBlobSizeInBytes, 0u);
  CHECK_EQ(stream.sample_mask.value, 0u); }
