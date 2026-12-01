#include "executor/d3d/d3d9_lent_copies.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "executor/source_memory.hpp"
#include "harness/executor/slice_store_rig.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::D3d9LentCopies;
using av::SliceStoreRig;
using av::SourceMemory;
using av::Status;
using av::d3d9proto::Rect;

namespace {

constexpr std::uint64_t handle = 0x51u;
constexpr std::uint32_t wide = 16u;
constexpr std::uint32_t high = 8u;
constexpr std::uint32_t pitch = wide * 4u;

class FakeSurface final : public IDirect3DSurface9 {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **object) override
    {
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override { return --references; }
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **device) override
    {
        *device = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, const void *, DWORD, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, void *, DWORD *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID) override { return E_NOTIMPL; }
    DWORD STDMETHODCALLTYPE   SetPriority(DWORD) override { return 0u; }
    DWORD STDMETHODCALLTYPE   GetPriority() override { return 0u; }
    void STDMETHODCALLTYPE    PreLoad() override {}
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_SURFACE; }
    HRESULT STDMETHODCALLTYPE GetContainer(REFIID, void **container) override
    {
        *container = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetDesc(D3DSURFACE_DESC *answer) override
    {
        *answer = desc;
        return refuse_desc ? E_FAIL : S_OK;
    }
    HRESULT STDMETHODCALLTYPE LockRect(D3DLOCKED_RECT *, const RECT *, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE UnlockRect() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetDC(HDC *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE ReleaseDC(HDC) override { return E_NOTIMPL; }

    D3DSURFACE_DESC desc = {D3DFMT_A8R8G8B8, D3DRTYPE_SURFACE, 0u, D3DPOOL_DEFAULT, D3DMULTISAMPLE_NONE, 0u, wide, high};
    ULONG           references = 1u;
    bool            refuse_desc = false;
};

char never_called;

// Every refusal below is decided before the device is used, so any pointer stands in for it.
IDirect3DDevice9 *device() { return reinterpret_cast<IDirect3DDevice9 *>(&never_called); }

const Rect whole = {0, 0, static_cast<std::int32_t>(wide), static_cast<std::int32_t>(high)};

struct Rig {
    SliceStoreRig  stores;
    SourceMemory  &memory = *stores.store(1u);
    FakeSurface    surface;
    D3d9LentCopies copies{stores.platform()};
};

void nothing_issued(const D3d9LentCopies &copies)
{
    CHECK(copies.issued() == 0u);
    CHECK(copies.reached() == 0u);
    CHECK(!copies.pending());
}

}

TEST(d3d9_lent_copies, a_fresh_set_has_issued_reached_and_left_pending_nothing)
{ Rig rig;
  nothing_issued(rig.copies);
  rig.copies.reap();
  rig.copies.forget_device(device());
  rig.copies.release();
  nothing_issued(rig.copies); }

TEST(d3d9_lent_copies, a_copy_naming_no_device_surface_or_memory_handle_is_refused)
{ Rig rig;
  CHECK_STATUS(rig.copies.copy(nullptr, &rig.surface, whole, handle, rig.memory, pitch, 0u, 0u), Status::invalid_parameter);
  CHECK_STATUS(rig.copies.copy(device(), nullptr, whole, handle, rig.memory, pitch, 0u, 0u), Status::invalid_parameter);
  CHECK_STATUS(rig.copies.copy(device(), &rig.surface, whole, 0u, rig.memory, pitch, 0u, 0u), Status::invalid_parameter);
  CHECK_EQ(rig.surface.references, 1u);
  nothing_issued(rig.copies); }

TEST(d3d9_lent_copies, a_surface_that_cannot_describe_itself_or_is_multisampled_is_not_supported)
{ Rig rig;
  rig.surface.refuse_desc = true;
  CHECK_STATUS(rig.copies.copy(device(), &rig.surface, whole, handle, rig.memory, pitch, 0u, 0u), Status::not_supported);
  rig.surface.refuse_desc = false;
  rig.surface.desc.MultiSampleType = D3DMULTISAMPLE_4_SAMPLES;
  CHECK_STATUS(rig.copies.copy(device(), &rig.surface, whole, handle, rig.memory, pitch, 0u, 0u), Status::not_supported);
  nothing_issued(rig.copies); }

TEST(d3d9_lent_copies, an_area_that_is_empty_or_leaves_the_surface_is_refused)
{ Rig rig;
  const Rect empty = {4, 4, 4, 8};
  const Rect upside_down = {0, 6, 8, 2};
  const Rect negative = {-1, 0, 4, 4};
  const Rect too_wide = {0, 0, static_cast<std::int32_t>(wide) + 1, 4};
  const Rect too_high = {0, 0, 4, static_cast<std::int32_t>(high) + 1};
  const Rect refused[] = {empty, upside_down, negative, too_wide, too_high};
  for (const Rect &area : refused)
      CHECK_STATUS(rig.copies.copy(device(), &rig.surface, area, handle, rig.memory, pitch, 0u, 0u),
                   Status::invalid_parameter);
  nothing_issued(rig.copies); }

TEST(d3d9_lent_copies, a_block_compressed_surface_or_a_pitch_off_the_texel_size_is_refused)
{ Rig rig;
  CHECK_STATUS(rig.copies.copy(device(), &rig.surface, whole, handle, rig.memory, pitch + 2u, 0u, 0u),
               Status::invalid_parameter);
  rig.surface.desc.Format = D3DFMT_DXT1;
  CHECK_STATUS(rig.copies.copy(device(), &rig.surface, whole, handle, rig.memory, pitch, 0u, 0u),
               Status::invalid_parameter);
  nothing_issued(rig.copies); }

TEST(d3d9_lent_copies, rows_that_run_past_the_pitch_or_past_the_lent_memory_are_refused)
{ Rig rig;
  CHECK_STATUS(rig.copies.copy(device(), &rig.surface, whole, handle, rig.memory, pitch, 1u, 0u), Status::invalid_parameter);
  CHECK_STATUS(rig.copies.copy(device(), &rig.surface, whole, handle, rig.memory, pitch - 4u, 0u, 0u),
               Status::invalid_parameter);
  const std::uint32_t rows = static_cast<std::uint32_t>(rig.memory.size() / pitch);
  CHECK_STATUS(rig.copies.copy(device(), &rig.surface, whole, handle, rig.memory, pitch, 0u, rows - high + 1u),
               Status::invalid_parameter);
  nothing_issued(rig.copies); }
