#include "executor/d3d/d3d12_indirect_stride.hpp"
#include "executor/d3d/d3d12_root_layout.hpp"
#include "harness/executor/private_data_object.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::D3d12IndirectStride;
using av::D3d12RootLayout;
using av::PrivateDataObject;

TEST(d3d12_indirect_stride, stamped_on_a_signature_it_reads_back)
{ PrivateDataObject<ID3D12CommandSignature> signature;
  CHECK(D3d12IndirectStride(20u).stamp(&signature));
  D3d12IndirectStride stride;
  CHECK(stride.read(&signature));
  CHECK(stride.reaches(0u, 3u, 60u));
  CHECK(!stride.reaches(0u, 4u, 60u)); }

TEST(d3d12_indirect_stride, reaches_only_whole_commands_inside_the_buffer)
{ const D3d12IndirectStride stride(16u);
  CHECK(stride.reaches(16u, 2u, 48u));
  CHECK(!stride.reaches(20u, 2u, 48u));
  CHECK(!stride.reaches(18u, 1u, 48u));
  CHECK(!stride.reaches(52u, 0u, 48u));
  CHECK(stride.reaches(48u, 0u, 48u));
  CHECK(!stride.reaches(0u, 0xFFFFFFFFu, 1u << 20u)); }

TEST(d3d12_indirect_stride, a_signature_that_keeps_none_gives_none_back)
{ PrivateDataObject<ID3D12CommandSignature> refusing;
  refusing.refuse();
  CHECK(!D3d12IndirectStride(16u).stamp(&refusing));
  D3d12IndirectStride stride;
  CHECK(!stride.read(&refusing));
  PrivateDataObject<ID3D12CommandSignature> other;
  CHECK(D3d12IndirectStride(16u).stamp(&other));
  other.resize(2u);
  CHECK(!stride.read(&other)); }

TEST(d3d12_indirect_stride, a_signature_stamped_with_its_root_runs_only_under_that_root_on_its_pipeline)
{ PrivateDataObject<ID3D12CommandSignature> signature;
  CHECK(D3d12IndirectStride(20u, true, 1u, 5u).stamp(&signature));
  D3d12IndirectStride stride;
  CHECK_EQ(stride.pipeline(), 0u);
  CHECK(stride.runs_under(nullptr));
  CHECK(stride.read(&signature));
  CHECK(stride.addressed());
  CHECK_EQ(stride.pipeline(), 1u);
  CHECK(stride.reaches(0u, 3u, 60u));
  const av::d3d12proto::RootParameter none = {};
  const D3d12RootLayout made_for(&none, 1u, 5u), other(&none, 1u, 6u);
  CHECK(stride.runs_under(&made_for));
  CHECK(!stride.runs_under(&other));
  CHECK(!stride.runs_under(nullptr));
  CHECK(D3d12IndirectStride(16u, false).runs_under(&other)); }
