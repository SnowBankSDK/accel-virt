#include "executor/d3d/d3d9_row_surfaces.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "executor/source_memory.hpp"
#include "harness/executor/slice_store_rig.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::D3d9RowSurfaces;
using av::SliceStoreRig;
using av::SourceMemory;
using av::Status;

namespace {

constexpr std::uint32_t xrgb = static_cast<std::uint32_t>(D3DFMT_X8R8G8B8);
constexpr std::uint32_t argb = static_cast<std::uint32_t>(D3DFMT_A8R8G8B8);
constexpr std::uint32_t rgb565 = static_cast<std::uint32_t>(D3DFMT_R5G6B5);
constexpr std::uint32_t dxt1 = static_cast<std::uint32_t>(D3DFMT_DXT1);
constexpr std::uint32_t wide = 16u;
constexpr std::uint32_t pitch = wide * 4u;

char never_called;

// The refusals below are decided before the device is used, so any pointer stands in for it.
IDirect3DDevice9 *device() { return reinterpret_cast<IDirect3DDevice9 *>(&never_called); }

IUnknown *stale() { return reinterpret_cast<IUnknown *>(&never_called); }

}

TEST(d3d9_row_surfaces, a_surface_of_no_device_kind_or_size_is_refused_and_nothing_is_made)
{ SliceStoreRig rig;
  SourceMemory &memory = *rig.store(1u);
  D3d9RowSurfaces rows(rig.platform());
  IUnknown *made = stale();
  CHECK_STATUS(rows.make(nullptr, D3d9RowSurfaces::kind_surface, wide, 4u, xrgb, memory, pitch, made),
               Status::invalid_parameter);
  CHECK(made == nullptr);
  made = stale();
  CHECK_STATUS(rows.make(device(), 0u, wide, 4u, xrgb, memory, pitch, made), Status::invalid_parameter);
  CHECK(made == nullptr);
  CHECK_STATUS(rows.make(device(), 3u, wide, 4u, xrgb, memory, pitch, made), Status::invalid_parameter);
  CHECK_STATUS(rows.make(device(), D3d9RowSurfaces::kind_texture, 0u, 4u, xrgb, memory, pitch, made),
               Status::invalid_parameter);
  CHECK_STATUS(rows.make(device(), D3d9RowSurfaces::kind_texture, wide, 0u, xrgb, memory, pitch, made),
               Status::invalid_parameter);
  CHECK(made == nullptr); }

TEST(d3d9_row_surfaces, only_32_bit_rgb_formats_are_drawn_as_rows)
{ SliceStoreRig rig;
  SourceMemory &memory = *rig.store(1u);
  D3d9RowSurfaces rows(rig.platform());
  IUnknown *made = stale();
  CHECK_STATUS(rows.make(device(), D3d9RowSurfaces::kind_surface, wide, 4u, rgb565, memory, pitch, made),
               Status::not_supported);
  CHECK(made == nullptr);
  CHECK_STATUS(rows.make(device(), D3d9RowSurfaces::kind_surface, wide, 4u, dxt1, memory, pitch, made),
               Status::not_supported);
  CHECK_STATUS(rows.make(device(), D3d9RowSurfaces::kind_surface, wide, 4u, 0u, memory, pitch, made),
               Status::not_supported); }

TEST(d3d9_row_surfaces, rows_that_overlap_are_misaligned_or_run_past_the_memory_are_refused)
{ SliceStoreRig rig;
  SourceMemory &memory = *rig.store(1u);
  D3d9RowSurfaces rows(rig.platform());
  IUnknown *made = stale();
  CHECK_STATUS(rows.make(device(), D3d9RowSurfaces::kind_surface, wide, 4u, argb, memory, pitch - 4u, made),
               Status::invalid_parameter);
  CHECK_STATUS(rows.make(device(), D3d9RowSurfaces::kind_surface, wide, 4u, argb, memory, pitch + 2u, made),
               Status::invalid_parameter);
  const std::uint32_t fitting = static_cast<std::uint32_t>(memory.size() / pitch);
  CHECK_STATUS(rows.make(device(), D3d9RowSurfaces::kind_surface, wide, fitting + 1u, argb, memory, pitch, made),
               Status::invalid_parameter);
  CHECK_STATUS(rows.make(device(), D3d9RowSurfaces::kind_surface, wide + 1u, fitting, argb, memory, pitch + 4u, made),
               Status::invalid_parameter);
  CHECK(made == nullptr); }

TEST(d3d9_row_surfaces, a_surface_over_no_device_or_no_shared_texture_or_of_no_kind_is_refused)
{ SliceStoreRig rig;
  D3d9RowSurfaces rows(rig.platform());
  av::D3d11HostDevice owner(rig.lines());
  ID3D11Texture2D *const shared = reinterpret_cast<ID3D11Texture2D *>(&never_called);
  IUnknown *made = stale();
  CHECK_STATUS(rows.make_over(nullptr, D3d9RowSurfaces::kind_texture, owner, shared, made), Status::invalid_parameter);
  CHECK(made == nullptr);
  made = stale();
  CHECK_STATUS(rows.make_over(device(), D3d9RowSurfaces::kind_texture, owner, nullptr, made), Status::invalid_parameter);
  CHECK(made == nullptr);
  CHECK_STATUS(rows.make_over(device(), 0u, owner, shared, made), Status::invalid_parameter);
  CHECK(made == nullptr); }

TEST(d3d9_row_surfaces, a_shared_texture_a_host_device_that_is_not_open_cannot_carry_is_not_supported)
{ SliceStoreRig rig;
  D3d9RowSurfaces rows(rig.platform());
  av::D3d11HostDevice owner(rig.lines());
  IUnknown *made = stale();
  CHECK_STATUS(rows.make_over(device(), D3d9RowSurfaces::kind_surface, owner,
                              reinterpret_cast<ID3D11Texture2D *>(&never_called), made),
               Status::not_supported);
  CHECK(made == nullptr); }
