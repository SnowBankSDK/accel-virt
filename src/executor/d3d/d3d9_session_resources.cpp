#include "core/support/scope_exit.hpp"
#include "core/log/driver_log.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/d3d/d3d9_session.hpp"
#include "executor/d3d/d3d9_surface_rect.hpp"
#include "executor/d3d/d3d9_texture_write.hpp"
#include "executor/d3d/leased_objects.hpp"
#include "executor/sharing/session_shares.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/d3d9_host_device.hpp"
#include "proto/d3d/d3d9_present_format.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "executor/d3d/shared_surfaces.hpp"
#include "executor/import_table.hpp"
#include "executor/source_memory.hpp"
#include "executor/d3d/frame_stager.hpp"
#include "executor/d3d/staged_frame.hpp"
#include "proto/d3d/buffer_slice_support.hpp"
#include "proto/resources/surface_point.hpp"
#include "proto/resources/subresource_layout.hpp"
#include "proto/d3d/d3d9_format_layout.hpp"
#include "proto/d3d/resource_footprint.hpp"

#include <string.h>

namespace av {

namespace {

constexpr uint32_t kind_render_target = 1u;
constexpr uint32_t kind_depth_stencil = 2u;
constexpr uint32_t kind_offscreen_plain = 3u;
constexpr uint32_t flag_lockable_or_discard = 0x1u;
constexpr uint32_t type_2d = 1u;
constexpr uint32_t type_cube = 2u;
constexpr uint32_t type_volume = 3u;
constexpr uint32_t cube_faces = 6u;
constexpr uint32_t max_levels = 15u;
constexpr uint32_t max_buffer_bytes = 256u << 20u;
constexpr uint32_t max_multisample = D3DMULTISAMPLE_16_SAMPLES;
constexpr uint32_t usage_kept = D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL | D3DUSAGE_DYNAMIC |
                                D3DUSAGE_AUTOGENMIPMAP | D3DUSAGE_WRITEONLY | D3DUSAGE_POINTS |
                                D3DUSAGE_RTPATCHES | D3DUSAGE_NPATCHES | D3DUSAGE_DMAP;
constexpr uint32_t write_flags = D3DLOCK_DISCARD | D3DLOCK_NOOVERWRITE;

bool host_pool(uint32_t pool, uint32_t usage, D3DPOOL &placed)
{
    AV_SCOPE("host_pool");
    if (pool != D3DPOOL_DEFAULT && pool != D3DPOOL_MANAGED) return false;
    placed = (usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL | D3DUSAGE_DYNAMIC)) != 0u ? D3DPOOL_DEFAULT
                                                                                             : D3DPOOL_MANAGED;
    return true;
}

DWORD lock_flags(D3DPOOL pool, uint32_t flags)
{
    AV_SCOPE("lock_flags");
    return pool == D3DPOOL_DEFAULT ? flags & write_flags : 0u;
}

class PresentedSurface final : public FrameStager {
public:
    PresentedSurface(D3d9HostDevice &host, IDirect3DDevice9 *device, IDirect3DSurface9 *source);

    StagedFrame *stage() override;

private:
    D3d9HostDevice    &host_;
    IDirect3DDevice9  *device_;
    IDirect3DSurface9 *source_;
};

PresentedSurface::PresentedSurface(D3d9HostDevice &host, IDirect3DDevice9 *device, IDirect3DSurface9 *source)
    : host_(host), device_(device), source_(source)
{
    AV_SCOPE("PresentedSurface::PresentedSurface");
}

StagedFrame *PresentedSurface::stage()
{
    AV_SCOPE("PresentedSurface::stage");
    D3DSURFACE_DESC desc = {};
    if (FAILED(source_->GetDesc(&desc)) || (desc.Format != D3DFMT_X8R8G8B8 && desc.Format != D3DFMT_A8R8G8B8))
        return nullptr;
    return host_.stage_frame(device_, source_, desc.Width, desc.Height, static_cast<uint32_t>(desc.Format),
                             desc.MultiSampleType != D3DMULTISAMPLE_NONE);
}

}

bool D3d9Session::on_CreateSurface9(uint32_t surface, uint32_t kind, uint32_t width, uint32_t height,
                                    uint32_t format, uint32_t multisample, uint32_t quality, uint32_t flags)
{
    AV_SCOPE("D3d9Session::on_CreateSurface9");
    if (device() == nullptr || width == 0u || height == 0u || width > max_dimension || height > max_dimension ||
        multisample > max_multisample)
        return false;
    IDirect3DDevice9 *const host = device();
    leased_.charge(ResourceFootprint(format, width, height, 1u, 1u, 1u, multisample).bytes());
    const ScopeExit         settled([this] { leased_.settle(); });
    const D3DFORMAT         as = static_cast<D3DFORMAT>(format);
    const auto              samples = static_cast<D3DMULTISAMPLE_TYPE>(multisample);
    const BOOL              flag = (flags & flag_lockable_or_discard) != 0u ? TRUE : FALSE;
    IDirect3DSurface9      *made = nullptr;
    HRESULT                 result = D3DERR_INVALIDCALL;
    switch (kind) {
    case kind_render_target:
        result = host->CreateRenderTarget(width, height, as, samples, quality, flag, &made, nullptr);
        break;
    case kind_depth_stencil:
        result = host->CreateDepthStencilSurface(width, height, as, samples, quality, flag, &made, nullptr);
        break;
    case kind_offscreen_plain:
        result = host->CreateOffscreenPlainSurface(width, height, as, D3DPOOL_DEFAULT, &made, nullptr);
        break;
    default: return false;
    }
    return SUCCEEDED(result) && keep(surface, D3dObjectKind::surface9, made);
}

bool D3d9Session::on_CreateTexture9(uint32_t texture, uint32_t type, uint32_t width, uint32_t height,
                                    uint32_t depth, uint32_t levels, uint32_t usage, uint32_t format, uint32_t pool)
{
    AV_SCOPE("D3d9Session::on_CreateTexture9");
    D3DPOOL placed = D3DPOOL_DEFAULT;
    if (device() == nullptr || width == 0u || height == 0u || depth == 0u || width > max_dimension ||
        height > max_dimension || depth > max_dimension || levels > max_levels || (usage & ~usage_kept) != 0u ||
        !host_pool(pool, usage, placed))
        return false;
    IDirect3DDevice9 *const host = device();
    const uint32_t          faces = type == type_cube ? cube_faces : 1u;
    leased_.charge(ResourceFootprint(format, width, height, type == type_volume ? depth : 1u,
                                                               faces, levels, 1u).bytes());
    const ScopeExit         settled([this] { leased_.settle(); });
    const D3DFORMAT         as = static_cast<D3DFORMAT>(format);
    IUnknown               *made = nullptr;
    HRESULT                 result = D3DERR_INVALIDCALL;
    D3dObjectKind           kept = D3dObjectKind::texture9;
    if (type == type_2d && depth == 1u) {
        IDirect3DTexture9 *texture2d = nullptr;
        result = host->CreateTexture(width, height, levels, usage, as, placed, &texture2d, nullptr);
        made = texture2d;
    } else if (type == type_cube && width == height && depth == 1u) {
        IDirect3DCubeTexture9 *cube = nullptr;
        result = host->CreateCubeTexture(width, levels, usage, as, placed, &cube, nullptr);
        made = cube;
        kept = D3dObjectKind::cube_texture9;
    } else if (type == type_volume) {
        IDirect3DVolumeTexture9 *volume = nullptr;
        result = host->CreateVolumeTexture(width, height, depth, levels, usage, as, placed, &volume, nullptr);
        made = volume;
        kept = D3dObjectKind::volume_texture9;
    }
    return SUCCEEDED(result) && keep(texture, kept, made);
}

bool D3d9Session::on_CreateVertexBuffer9(uint32_t buffer, uint32_t length, uint32_t usage, uint32_t fvf,
                                         uint32_t pool)
{
    AV_SCOPE("D3d9Session::on_CreateVertexBuffer9");
    D3DPOOL placed = D3DPOOL_DEFAULT;
    if (device() == nullptr || length == 0u || length > max_buffer_bytes || (usage & ~usage_kept) != 0u ||
        !host_pool(pool, usage, placed))
        return false;
    leased_.charge(ResourceFootprint(length, 0u).bytes());
    const ScopeExit         settled([this] { leased_.settle(); });
    IDirect3DVertexBuffer9 *made = nullptr;
    const HRESULT result = device()->CreateVertexBuffer(length, usage, fvf, placed, &made, nullptr);
    return SUCCEEDED(result) && keep(buffer, D3dObjectKind::vertex_buffer9, made);
}

bool D3d9Session::on_CreateIndexBuffer9(uint32_t buffer, uint32_t length, uint32_t usage, uint32_t format,
                                        uint32_t pool)
{
    AV_SCOPE("D3d9Session::on_CreateIndexBuffer9");
    D3DPOOL placed = D3DPOOL_DEFAULT;
    if (device() == nullptr || length == 0u || length > max_buffer_bytes || (usage & ~usage_kept) != 0u ||
        (format != D3DFMT_INDEX16 && format != D3DFMT_INDEX32) || !host_pool(pool, usage, placed))
        return false;
    leased_.charge(ResourceFootprint(length, 0u).bytes());
    const ScopeExit        settled([this] { leased_.settle(); });
    IDirect3DIndexBuffer9 *made = nullptr;
    const HRESULT          result = device()->CreateIndexBuffer(
        length, usage, static_cast<D3DFORMAT>(format), placed, &made, nullptr);
    return SUCCEEDED(result) && keep(buffer, D3dObjectKind::index_buffer9, made);
}

bool D3d9Session::on_WriteTexture9(uint32_t texture, uint32_t subresource, const d3d9proto::Box &box,
                                   uint32_t row_pitch, uint32_t slice_pitch, uint32_t flags, const uint8_t *data,
                                   uint64_t data_size)
{
    AV_SCOPE("D3d9Session::on_WriteTexture9");
    lanes_.touch(device());
    if (mine<IDirect3DVolumeTexture9>(texture, D3dObjectKind::volume_texture9) != nullptr)
        return write_volume(texture, subresource, box, row_pitch, slice_pitch, flags, data, data_size);
    if (mine<IDirect3DSurface9>(texture, D3dObjectKind::surface9) != nullptr)
        return write_surface(texture, subresource, box, row_pitch, data, data_size);
    return write_level(texture, subresource, box, row_pitch, flags, data, data_size);
}

bool D3d9Session::write_level(uint32_t texture, uint32_t subresource, const d3d9proto::Box &box, uint32_t row_pitch,
                              uint32_t flags, const uint8_t *data, uint64_t data_size)
{
    AV_SCOPE("D3d9Session::write_level");
    auto *const flat = mine<IDirect3DTexture9>(texture, D3dObjectKind::texture9);
    auto *const cube = flat == nullptr ? mine<IDirect3DCubeTexture9>(texture, D3dObjectKind::cube_texture9) : nullptr;
    IDirect3DBaseTexture9 *const base = flat != nullptr ? static_cast<IDirect3DBaseTexture9 *>(flat) : cube;
    if (base == nullptr) return false;
    const uint32_t levels = base->GetLevelCount();
    const SubresourceLayout subresources(levels, cube != nullptr ? cube_faces : 1u, 1u);
    if (!subresources.holds(subresource)) return false;
    const uint32_t level = subresources.mip_of(subresource);
    const uint32_t face = subresources.layer_of(subresource);
    D3DSURFACE_DESC desc = {};
    if (FAILED(flat != nullptr ? flat->GetLevelDesc(level, &desc) : cube->GetLevelDesc(level, &desc))) return false;
    const D3d9FormatLayout layout(static_cast<uint32_t>(desc.Format));
    const D3d9TextureWrite write(box, row_pitch, 0u, data_size, layout);
    if (!write.fits(desc.Width, desc.Height, 1u)) return false;
    const RECT     area = {static_cast<LONG>(box.left), static_cast<LONG>(box.top), static_cast<LONG>(box.right),
                           static_cast<LONG>(box.bottom)};
    D3DLOCKED_RECT locked = {};
    const DWORD    lock = lock_flags(desc.Pool, flags);
    const HRESULT  opened = flat != nullptr ? flat->LockRect(level, &locked, &area, lock)
                                            : cube->LockRect(static_cast<D3DCUBEMAP_FACES>(face), level, &locked, &area,
                                                             lock);
    if (FAILED(opened)) return false;
    const bool fits = static_cast<uint32_t>(locked.Pitch) >= write.row_bytes();
    for (uint32_t row = 0u; fits && row < write.rows(); row++)
        memcpy(static_cast<uint8_t *>(locked.pBits) + uint64_t{row} * static_cast<uint32_t>(locked.Pitch),
               data + uint64_t{row} * row_pitch, write.row_bytes());
    if (flat != nullptr) flat->UnlockRect(level);
    else cube->UnlockRect(static_cast<D3DCUBEMAP_FACES>(face), level);
    return fits;
}

bool D3d9Session::write_volume(uint32_t texture, uint32_t subresource, const d3d9proto::Box &box,
                               uint32_t row_pitch, uint32_t slice_pitch, uint32_t flags, const uint8_t *data,
                               uint64_t data_size)
{
    AV_SCOPE("D3d9Session::write_volume");
    auto *const volume = mine<IDirect3DVolumeTexture9>(texture, D3dObjectKind::volume_texture9);
    D3DVOLUME_DESC desc = {};
    if (subresource >= volume->GetLevelCount() || FAILED(volume->GetLevelDesc(subresource, &desc))) return false;
    const D3d9FormatLayout layout(static_cast<uint32_t>(desc.Format));
    const D3d9TextureWrite write(box, row_pitch, slice_pitch, data_size, layout);
    if (!write.fits(desc.Width, desc.Height, desc.Depth)) return false;
    const D3DBOX  area = {box.left, box.top, box.right, box.bottom, box.front, box.back};
    D3DLOCKED_BOX locked = {};
    if (FAILED(volume->LockBox(subresource, &locked, &area, lock_flags(desc.Pool, flags)))) return false;
    const bool fits = static_cast<uint32_t>(locked.RowPitch) >= write.row_bytes() &&
                      static_cast<uint64_t>(locked.SlicePitch) >=
                          uint64_t{static_cast<uint32_t>(locked.RowPitch)} * write.rows();
    for (uint32_t slice = 0u; fits && slice < write.slices(); slice++)
        for (uint32_t row = 0u; row < write.rows(); row++)
            memcpy(static_cast<uint8_t *>(locked.pBits) + uint64_t{slice} * static_cast<uint32_t>(locked.SlicePitch) +
                       uint64_t{row} * static_cast<uint32_t>(locked.RowPitch),
                   data + uint64_t{slice} * slice_pitch + uint64_t{row} * row_pitch, write.row_bytes());
    volume->UnlockBox(subresource);
    return fits;
}

bool D3d9Session::write_surface(uint32_t id, uint32_t subresource, const d3d9proto::Box &box, uint32_t row_pitch,
                                const uint8_t *data, uint64_t data_size)
{
    AV_SCOPE("D3d9Session::write_surface");
    auto *const     target = mine<IDirect3DSurface9>(id, D3dObjectKind::surface9);
    D3DSURFACE_DESC desc = {};
    if (subresource != 0u || FAILED(target->GetDesc(&desc))) return false;
    const D3d9FormatLayout layout(static_cast<uint32_t>(desc.Format));
    const D3d9TextureWrite write(box, row_pitch, 0u, data_size, layout);
    if (!write.fits(desc.Width, desc.Height, 1u)) return false;
    const auto copy = [&](const D3DLOCKED_RECT &locked) {
        if (static_cast<uint32_t>(locked.Pitch) < write.row_bytes()) return false;
        for (uint32_t row = 0u; row < write.rows(); row++)
            memcpy(static_cast<uint8_t *>(locked.pBits) + uint64_t{row} * static_cast<uint32_t>(locked.Pitch),
                   data + uint64_t{row} * row_pitch, write.row_bytes());
        return true;
    };
    const RECT     area = {static_cast<LONG>(box.left), static_cast<LONG>(box.top), static_cast<LONG>(box.right),
                           static_cast<LONG>(box.bottom)};
    D3DLOCKED_RECT locked = {};
    if (SUCCEEDED(target->LockRect(&locked, &area, 0u))) {
        const bool fits = copy(locked);
        target->UnlockRect();
        return fits;
    }
    IDirect3DSurface9 *staging = nullptr;
    if (FAILED(device()->CreateOffscreenPlainSurface(box.right - box.left, box.bottom - box.top, desc.Format,
                                                     D3DPOOL_SYSTEMMEM, &staging, nullptr)))
        return false;
    ScopeExit release([staging] { staging->Release(); });
    if (FAILED(staging->LockRect(&locked, nullptr, 0u))) return false;
    const bool fits = copy(locked);
    staging->UnlockRect();
    const POINT at = {static_cast<LONG>(box.left), static_cast<LONG>(box.top)};
    return fits && SUCCEEDED(device()->UpdateSurface(staging, nullptr, target, &at));
}

bool D3d9Session::on_WriteBuffer9(uint32_t buffer, uint32_t offset, uint32_t flags, const uint8_t *data,
                                  uint64_t data_size)
{
    AV_SCOPE("D3d9Session::on_WriteBuffer9");
    auto *const vertices = mine<IDirect3DVertexBuffer9>(buffer, D3dObjectKind::vertex_buffer9);
    auto *const indices = vertices == nullptr ? mine<IDirect3DIndexBuffer9>(buffer, D3dObjectKind::index_buffer9)
                                              : nullptr;
    if (vertices == nullptr && indices == nullptr) return false;
    D3DVERTEXBUFFER_DESC vertex_desc = {};
    D3DINDEXBUFFER_DESC  index_desc = {};
    if (vertices != nullptr) vertices->GetDesc(&vertex_desc);
    else indices->GetDesc(&index_desc);
    const uint64_t size = vertices != nullptr ? vertex_desc.Size : index_desc.Size;
    const DWORD    lock = lock_flags(vertices != nullptr ? vertex_desc.Pool : index_desc.Pool, flags);
    if (data_size == 0u || data_size > size || offset > size - data_size) return false;
    if (!slices_.detach(buffer, buffer_object(buffer))) return false;
    void *mapped = nullptr;
    const HRESULT opened =
        vertices != nullptr ? vertices->Lock(offset, static_cast<UINT>(data_size), &mapped, lock)
                            : indices->Lock(offset, static_cast<UINT>(data_size), &mapped, lock);
    if (FAILED(opened)) return false;
    memcpy(mapped, data, data_size);
    if (vertices != nullptr) vertices->Unlock();
    else indices->Unlock();
    return true;
}

bool D3d9Session::on_QueryBufferSlices9(uint32_t &supported)
{
    AV_SCOPE("D3d9Session::on_QueryBufferSlices9");
    supported = static_cast<uint32_t>(slices_.supported() ? BufferSliceSupport::direct3d9 : BufferSliceSupport::none);
    return true;
}

bool D3d9Session::on_QueryDeviceSlices9(uint32_t &supported)
{
    AV_SCOPE("D3d9Session::on_QueryDeviceSlices9");
    supported = static_cast<uint32_t>(device() != nullptr && slices_.probe(device()) ? BufferSliceSupport::direct3d9
                                                                                     : BufferSliceSupport::none);
    return true;
}

bool D3d9Session::on_BindBufferSlice9(uint32_t buffer, uint64_t memory, uint64_t offset, uint64_t bytes)
{
    AV_SCOPE("D3d9Session::on_BindBufferSlice9");
    IDirect3DResource9 *const found = buffer_object(buffer);
    if (device() == nullptr || found == nullptr || owned(buffer, found->GetType() == D3DRTYPE_VERTEXBUFFER
                                                                  ? D3dObjectKind::vertex_buffer9
                                                                  : D3dObjectKind::index_buffer9) == nullptr)
        return false;
    return slices_.bind(device(), buffer, found, memory, offset, bytes);
}

bool D3d9Session::on_GenerateMips9(uint32_t texture, uint32_t filter)
{
    AV_SCOPE("D3d9Session::on_GenerateMips9");
    lanes_.touch(device());
    auto *const flat = mine<IDirect3DTexture9>(texture, D3dObjectKind::texture9);
    IDirect3DBaseTexture9 *const base =
        flat != nullptr ? static_cast<IDirect3DBaseTexture9 *>(flat)
                        : mine<IDirect3DCubeTexture9>(texture, D3dObjectKind::cube_texture9);
    if (base == nullptr || filter == D3DTEXF_NONE || filter > D3DTEXF_ANISOTROPIC ||
        FAILED(base->SetAutoGenFilterType(static_cast<D3DTEXTUREFILTERTYPE>(filter))))
        return false;
    base->GenerateMipSubLevels();
    return true;
}

IDirect3DSurface9 *D3d9Session::surface(uint32_t id, uint32_t subresource) const
{
    AV_SCOPE("D3d9Session::surface");
    auto *const plain = mine<IDirect3DSurface9>(id, D3dObjectKind::surface9);
    if (plain != nullptr) {
        if (subresource != 0u) return nullptr;
        plain->AddRef();
        return plain;
    }
    IDirect3DSurface9 *level = nullptr;
    auto *const        flat = mine<IDirect3DTexture9>(id, D3dObjectKind::texture9);
    if (flat != nullptr) {
        if (subresource >= flat->GetLevelCount() || FAILED(flat->GetSurfaceLevel(subresource, &level))) return nullptr;
        return level;
    }
    auto *const cube = mine<IDirect3DCubeTexture9>(id, D3dObjectKind::cube_texture9);
    if (cube == nullptr) return nullptr;
    const uint32_t levels = cube->GetLevelCount();
    const uint32_t face = subresource / levels;
    if (face >= cube_faces ||
        FAILED(cube->GetCubeMapSurface(static_cast<D3DCUBEMAP_FACES>(face), subresource % levels, &level)))
        return nullptr;
    return level;
}

bool D3d9Session::on_ReadSurface9(uint32_t surface_id, uint32_t subresource, uint32_t &hresult, uint32_t &width,
                                  uint32_t &height, uint32_t &format, uint32_t &pitch, uint8_t *pixels,
                                  uint64_t pixels_capacity, uint64_t &pixels_size)
{
    AV_SCOPE("D3d9Session::on_ReadSurface9");
    pixels_size = 0u;
    hresult = static_cast<uint32_t>(D3DERR_INVALIDCALL);
    IDirect3DSurface9 *const source = surface(surface_id, subresource);
    if (source == nullptr) return true;
    ScopeExit       release([source] { source->Release(); });
    D3DSURFACE_DESC desc = {};
    if (FAILED(source->GetDesc(&desc))) return true;
    width = desc.Width;
    height = desc.Height;
    format = static_cast<uint32_t>(desc.Format);
    hresult = static_cast<uint32_t>(read(source, pitch, pixels, pixels_capacity, pixels_size));
    return true;
}

// GetRenderTargetData copies only single-sampled surfaces: a multisampled render target is resolved first, as a present
// of it would be.
int32_t D3d9Session::read(IDirect3DSurface9 *source, uint32_t &pitch, uint8_t *pixels, uint64_t capacity,
                          uint64_t &written)
{
    AV_SCOPE("D3d9Session::read");
    D3DSURFACE_DESC desc = {};
    source->GetDesc(&desc);
    const uint64_t rows = D3d9FormatLayout(static_cast<uint32_t>(desc.Format)).rows(desc.Height);
    if (desc.Pool != D3DPOOL_DEFAULT) return copy_out(source, rows, pitch, pixels, capacity, written);
    IDirect3DSurface9 *copy = nullptr;
    const HRESULT      made = device()->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format,
                                                                    D3DPOOL_SYSTEMMEM, &copy, nullptr);
    if (FAILED(made)) return made;
    ScopeExit     release([copy] { copy->Release(); });
    const HRESULT copied = desc.MultiSampleType == D3DMULTISAMPLE_NONE ? device()->GetRenderTargetData(source, copy)
                                                                       : resolve_into(source, copy);
    if (FAILED(copied)) return copied;
    const int32_t answered = copy_out(copy, rows, pitch, pixels, capacity, written);
    // A copy the device was lost before running leaves the system-memory surface holding what it held before.
    if (answered != D3D_OK || device()->TestCooperativeLevel() != D3DERR_DEVICELOST) return answered;
    written = 0u;
    return D3DERR_DEVICELOST;
}

int32_t D3d9Session::resolve_into(IDirect3DSurface9 *source, IDirect3DSurface9 *copy)
{
    AV_SCOPE("D3d9Session::resolve_into");
    D3DSURFACE_DESC desc = {};
    source->GetDesc(&desc);
    leased_.charge(
        ResourceFootprint(static_cast<uint32_t>(desc.Format), desc.Width, desc.Height, 1u, 1u, 1u, 1u).bytes());
    const ScopeExit    settled([this] { leased_.settle(); });
    IDirect3DSurface9 *resolved = nullptr;
    const HRESULT      made = device()->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE,
                                                           0u, FALSE, &resolved, nullptr);
    if (FAILED(made)) return made;
    ScopeExit     release([resolved] { resolved->Release(); });
    const HRESULT stretched = device()->StretchRect(source, nullptr, resolved, nullptr, D3DTEXF_NONE);
    if (FAILED(stretched)) return stretched;
    return device()->GetRenderTargetData(resolved, copy);
}

int32_t D3d9Session::copy_out(IDirect3DSurface9 *locked_surface, uint64_t rows, uint32_t &pitch, uint8_t *pixels,
                              uint64_t capacity, uint64_t &written)
{
    AV_SCOPE("D3d9Session::copy_out");
    D3DLOCKED_RECT locked = {};
    const HRESULT  opened = locked_surface->LockRect(&locked, nullptr, D3DLOCK_READONLY);
    if (FAILED(opened)) return opened;
    pitch = static_cast<uint32_t>(locked.Pitch);
    if (uint64_t{pitch} * rows > capacity) {
        locked_surface->UnlockRect();
        return D3DERR_MOREDATA;
    }
    memcpy(pixels, locked.pBits, rows * pitch);
    written = rows * pitch;
    locked_surface->UnlockRect();
    return D3D_OK;
}

bool D3d9Session::on_StretchRect9(uint32_t source, uint32_t source_subresource, const d3d9proto::Rect &source_rect,
                                  uint32_t destination, uint32_t destination_subresource,
                                  const d3d9proto::Rect &destination_rect, uint32_t filter)
{
    AV_SCOPE("D3d9Session::on_StretchRect9");
    lanes_.touch(device());
    if (filter > D3DTEXF_LINEAR) return false;
    IDirect3DSurface9 *const from = surface(source, source_subresource);
    IDirect3DSurface9 *const to = surface(destination, destination_subresource);
    ScopeExit release([from, to] {
        if (from != nullptr) from->Release();
        if (to != nullptr) to->Release();
    });
    if (from == nullptr || to == nullptr) return false;
    const RECT  from_area = {source_rect.left, source_rect.top, source_rect.right, source_rect.bottom};
    const RECT  to_area = {destination_rect.left, destination_rect.top, destination_rect.right,
                           destination_rect.bottom};
    const RECT *from_named = source_rect.right > source_rect.left ? &from_area : nullptr;
    const RECT *to_named = destination_rect.right > destination_rect.left ? &to_area : nullptr;
    return SUCCEEDED(device()->StretchRect(from, from_named, to, to_named,
                                                     static_cast<D3DTEXTUREFILTERTYPE>(filter)));
}

bool D3d9Session::on_ColorFill9(uint32_t surface_id, uint32_t subresource, const d3d9proto::Rect &rect,
                                uint32_t color)
{
    AV_SCOPE("D3d9Session::on_ColorFill9");
    lanes_.touch(device());
    IDirect3DSurface9 *const target = surface(surface_id, subresource);
    if (target == nullptr) return false;
    ScopeExit  release([target] { target->Release(); });
    const bool named = rect.right > rect.left;
    // The Direct3D 9 runtime keeps a fill inside its surface, and DXVK clears a block-compressed one with a compute
    // dispatch sized from the rect alone.
    D3DSURFACE_DESC desc = {};
    if (named && (FAILED(target->GetDesc(&desc)) || !D3d9SurfaceRect(rect).fits(desc.Width, desc.Height))) return false;
    const RECT area = {rect.left, rect.top, rect.right, rect.bottom};
    return SUCCEEDED(device()->ColorFill(target, named ? &area : nullptr, color));
}

bool D3d9Session::on_PresentPoint9(uint32_t surface_id, uint32_t subresource, uint64_t key, uint32_t point)
{
    AV_SCOPE("D3d9Session::on_PresentPoint9");
    lanes_.touch(device());
    if (device() == nullptr) return false;
    IDirect3DSurface9 *const source = surface(surface_id, subresource);
    if (source == nullptr) return false;
    ScopeExit             release([source] { source->Release(); });
    if (point == 0u && key != 0u) {
        const uint64_t *const aliased = aliases_.find(surface_id);
        if (aliased != nullptr && *aliased == key) {
            rows_.submit(device());
            if (shares_ != nullptr) shares_->written(key);
            return true;
        }
        const Status shown = flips_.flip(device(), source, key);
        if (shown != Status::ok && shown != Status::not_supported) lines_.note_hex("a primary's flip was not shared, key", key, 16u);
        return shown == Status::ok || shown == Status::not_supported;
    }
    if (surfaces_ == nullptr || host_ == nullptr) return true;
    PresentedSurface presented(*host_, device(), source);
    surfaces_->stage(SurfacePoint(key, point), SharedSurfaces::Staging::every_present, presented);
    return true;
}

bool D3d9Session::on_CopyToLent9(uint32_t surface_id, uint32_t subresource, const d3d9proto::Rect &source_rect,
                                 uint64_t memory, uint32_t pitch, uint32_t x, uint32_t y)
{
    AV_SCOPE("D3d9Session::on_CopyToLent9");
    lanes_.touch(device());
    SourceMemory *const lent = imports_ != nullptr ? imports_->named(memory) : nullptr;
    IDirect3DSurface9 *const source = lent != nullptr ? surface(surface_id, subresource) : nullptr;
    if (source == nullptr) return false;
    ScopeExit release([source] { source->Release(); });
    const Status copied = lent_.copy(device(), source, source_rect, memory, *lent, pitch, x, y);
    if (copied != Status::ok) lines_.note_hex("a copy into lent memory was refused, status", static_cast<uint32_t>(copied), 8u);
    return copied == Status::ok;
}

bool D3d9Session::on_CreateLentSurface9(uint32_t surface, uint32_t kind, uint32_t width, uint32_t height,
                                        uint32_t format, uint64_t memory, uint32_t pitch)
{
    AV_SCOPE("D3d9Session::on_CreateLentSurface9");
    if (device() == nullptr || width > max_dimension || height > max_dimension) return false;
    const SourceMemory *const lent = imports_ != nullptr ? imports_->named(memory) : nullptr;
    if (lent == nullptr) return false;
    IUnknown    *made = nullptr;
    const Status adopted = rows_.make(device(), kind, width, height, format, *lent, pitch, made);
    if (adopted != Status::ok) {
        lines_.note_hex("a surface over lent rows was refused, status", static_cast<uint32_t>(adopted), 8u);
        return false;
    }
    return keep(surface, kind == D3d9RowSurfaces::kind_texture ? D3dObjectKind::texture9 : D3dObjectKind::surface9,
                made);
}

bool D3d9Session::on_CreateSharedSurface9(uint32_t surface, uint32_t kind, uint32_t width, uint32_t height,
                                          uint32_t format, uint64_t key)
{
    AV_SCOPE("D3d9Session::on_CreateSharedSurface9");
    if (device() == nullptr || device11_ == nullptr || shares_ == nullptr || key == 0u || width == 0u ||
        height == 0u || width > max_dimension || height > max_dimension ||
        (format != static_cast<uint32_t>(D3DFMT_A8R8G8B8) && format != static_cast<uint32_t>(D3DFMT_X8R8G8B8)))
        return false;
    leased_.charge(ResourceFootprint(format, width, height, 1u, 1u, 1u, 0u).bytes());
    const ScopeExit       settled([this] { leased_.settle(); });
    D3D11_TEXTURE2D_DESC1 described = {};
    described.Width = width;
    described.Height = height;
    described.MipLevels = 1u;
    described.ArraySize = 1u;
    D3d9PresentFormat presented(DXGI_FORMAT_B8G8R8A8_UNORM);
    static_cast<void>(presented.take_ddi(format));
    described.Format = static_cast<DXGI_FORMAT>(presented.dxgi());
    described.SampleDesc.Count = 1u;
    described.Usage = D3D11_USAGE_DEFAULT;
    described.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    described.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
    device11_->lock(nullptr);
    ID3D11Texture2D *const shared = device11_->make_tiled(described);
    device11_->unlock();
    if (shared == nullptr) return false;
    const ScopeExit release([shared] { shared->Release(); });
    IUnknown       *made = nullptr;
    const Status    aliased = rows_.make_over(device(), kind, *device11_, shared, made);
    if (aliased != Status::ok) {
        lines_.note_hex("a shared surface was not made over its image, status", static_cast<uint32_t>(aliased), 8u);
        return false;
    }
    if (aliases_.reserve(aliases_.count() + 1u) != Status::ok) {
        made->Release();
        return false;
    }
    // The surface takes its id before its key is published or aliased to that id: keep refuses an id another object
    // holds, and a share or alias made first would outlive the refusal and name that other object.
    if (!keep(surface, kind == D3d9RowSurfaces::kind_texture ? D3dObjectKind::texture9 : D3dObjectKind::surface9, made))
        return false;
    if (shares_->publish_resource(key, shared, ShareOrigin::d3d11) != Status::ok) {
        static_cast<void>(on_Destroy9(surface));
        return false;
    }
    uint32_t slot = 0u;
    static_cast<void>(aliases_.insert(surface, key, slot));
    return true;
}

bool D3d9Session::on_OpenSharedSurface9(uint32_t surface, uint64_t key, uint32_t &hresult)
{
    AV_SCOPE("D3d9Session::on_OpenSharedSurface9");
    hresult = static_cast<uint32_t>(D3DERR_INVALIDCALL);
    if (device() == nullptr) return false;
    if (device11_ == nullptr || shares_ == nullptr || key == 0u) return true;
    IUnknown *const published = device11_->open_shared(shares_->domain(), key);
    if (published == nullptr) return true;
    const ScopeExit  release([published] { published->Release(); });
    ID3D11Texture2D *shared = nullptr;
    if (FAILED(published->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&shared)))) return true;
    const ScopeExit release_texture([shared] { shared->Release(); });
    IUnknown       *made = nullptr;
    if (rows_.make_over(device(), D3d9RowSurfaces::kind_texture, *device11_, shared, made) != Status::ok) return true;
    if (!keep(surface, D3dObjectKind::texture9, made)) return false;
    hresult = 0u;
    return true;
}

}
