#include "core/log/log_line.hpp"
#include "core/trace/function_scope.hpp"
#include "core/log/keyed_log.hpp"
#include "icd/d3d/map_intent.hpp"
#include "icd/d3d/map_read_answer.hpp"
#include "proto/generated/d3d/d3d_dispatch_client.h"
#include "um/d3d/d3d11_device.hpp"
#include "um/d3d/device_call.hpp"
#include "um/d3d/d3d_session.hpp"

namespace av::d3d11 {

void D3d11Device::map(D3D10DDI_HRESOURCE handle, UINT subresource, D3D10_DDI_MAP type, UINT map_flags,
                      D3D10DDI_MAPPED_SUBRESOURCE *mapped)
{
    AV_SCOPE("D3d11Device::map");
    slices_.trim();
    ResourceRecord &resource = record(handle);
    if (resource.shadow == nullptr || subresource >= subresource_count(resource) || mapped == nullptr) {
        set_error(E_INVALIDARG);
        return;
    }
    const d3d::MapIntent     intent(type);
    const d3d::MapReadAnswer answer(map_flags);
    if (!answer.waits() && intent.reads_back() && staging_pending(resource)) {
        still_drawing();
        return;
    }
    // The read itself holds the session's lock until it is answered; what it depends on is waited for before.
    if (answer.waits() && intent.reads_back() && staging_pending(resource)) wire().await_gpu(resource.wrote_on);
    if (parent_ != nullptr && intent.discards() && !leave_immediate_slice(resource)) {
        set_error(E_OUTOFMEMORY);
        return;
    }
    if (parent_ != nullptr && resource.shadow_local == 0u && !own_shadow(resource)) {
        set_error(E_OUTOFMEMORY);
        return;
    }
    if (resource.on_slice != 0u && intent.discards() && !rename_slice(resource)) {
        lines_.once("no slice free for a discarding map: the buffer is copied from then on");
        if (!leave_slice_for_copies(resource)) {
            set_error(E_OUTOFMEMORY);
            return;
        }
    }
    if (resource.on_slice != 0u) {
        mapped->pData = resource.shadow;
        mapped->RowPitch = static_cast<UINT>(resource.shadow_bytes);
        mapped->DepthPitch = static_cast<UINT>(resource.shadow_bytes);
        return;
    }
    if (resource.dimension == D3D10DDIRESOURCE_BUFFER && (resource.cpu_access & D3D10_DDI_CPU_ACCESS_WRITE) != 0u &&
        intent.writes() && !slices_.available())
        wire().note(ChannelCounter::copied_mappings, 1u);
    const uint32_t flags = intent.copy_flags();
    const size_t   offset = subresource_offset(resource, subresource);
    uint8_t *const at = resource.shadow + offset;
    const size_t   bytes = subresource_bytes(resource, subresource);
    // The read comes before the mapping opens, so a map whose read fails leaves no mapping open that no unmap closes.
    if (intent.reads_back() && !read_for_map(resource, subresource, at, bytes, answer)) return;
    if (intent.writes() && !open_map(resource, subresource, offset, bytes, flags)) {
        lines_.once("a map the device had no memory to hold open for writing");
        set_error(E_OUTOFMEMORY);
        return;
    }
    uint32_t width = 0u, height = 0u, depth = 0u;
    extent(resource, subresource, width, height, depth);
    mapped->pData = at;
    mapped->RowPitch = row_bytes(resource, width);
    mapped->DepthPitch = mapped->RowPitch * rows(resource, height);
}

bool D3d11Device::read_for_map(const ResourceRecord &resource, uint32_t subresource, uint8_t *at, size_t bytes,
                               const d3d::MapReadAnswer &answer)
{
    AV_SCOPE("D3d11Device::read_for_map");
    const HRESULT host = read_back(resource, subresource, at, bytes);
    if (resource.shadow_watched != 0u) shadows_.forget_writes(at, bytes);
    const HRESULT read = answer.of(host);
    if (read == S_OK) return true;
    if (read == DXGI_ERROR_WAS_STILL_DRAWING) {
        still_drawing();
        return false;
    }
    if (read == E_OUTOFMEMORY) {
        lines_.once("a map whose read the host had no memory for fails and leaves the device");
        set_error(E_OUTOFMEMORY);
        return false;
    }
    LogLine(lines_)
        .text("a map could not read back ")
        .number(bytes)
        .text(" bytes of format ")
        .number(resource.format)
        .text(", the host answering ")
        .hex(static_cast<uint32_t>(host), 8u)
        .write();
    if (read == DXGI_ERROR_DRIVER_INTERNAL_ERROR) internal_error(__func__);
    else lost(__func__);
    return false;
}

void D3d11Device::unmap(D3D10DDI_HRESOURCE handle, UINT subresource)
{
    AV_SCOPE("D3d11Device::unmap");
    ResourceRecord &resource = record(handle);
    if (resource.on_slice != 0u || resource.shadow == nullptr) return;
    icd::StagedMapping *const open = maps_.find(resource.stamp.id(), subresource);
    if (open == nullptr) return;
    const uint32_t flags = open->flags();
    maps_.close(*open);
    if (resource.shadow_watched != 0u && upload_written(resource, flags)) return;
    uint32_t width = 0u, height = 0u, depth = 0u;
    extent(resource, subresource, width, height, depth);
    const uint32_t line = row_bytes(resource, width);
    upload(resource, subresource, nullptr, resource.shadow + subresource_offset(resource, subresource), line,
           line * rows(resource, height), flags);
}

bool D3d11Device::open_map(const ResourceRecord &resource, uint32_t subresource, size_t offset, size_t bytes,
                           uint32_t flags)
{
    AV_SCOPE("D3d11Device::open_map");
    icd::StagedMapping *const open = maps_.find(resource.stamp.id(), subresource);
    if (open != nullptr) {
        open->reflag(flags);
        return true;
    }
    icd::StagedMapping *opened = nullptr;
    return maps_.lend(icd::StagedMapping(resource.stamp.id(), subresource, offset, bytes, flags),
                      resource.shadow + offset, opened) == Status::ok;
}

void D3d11Device::forget_maps(uint32_t id)
{
    AV_SCOPE("D3d11Device::forget_maps");
    static_cast<void>(maps_.close_if([id](const icd::StagedMapping &open) { return open.object() == id; }));
}

bool D3d11Device::upload_written(const ResourceRecord &resource, uint32_t flags)
{
    AV_SCOPE("D3d11Device::upload_written");
    if (!shadows_.take_written(resource.shadow, resource.shadow_bytes, written_)) return false;
    for (uint32_t index = 0u; index < written_.count(); index++) {
        const icd::WrittenRuns::Run run = written_.run(index);
        const D3D10_DDI_BOX box = {static_cast<LONG>(run.offset_), 0, 0, static_cast<LONG>(run.offset_ + run.bytes_), 1, 1};
        upload(resource, 0u, &box, resource.shadow + run.offset_, 0u, 0u, index == 0u ? flags : flags & ~d3d::MapIntent::copy_discard);
    }
    return true;
}

VOID D3d11Device::resource_map(D3D10DDI_HRESOURCE resource, UINT sub, D3D10_DDI_MAP type, UINT flags,
                               D3D10DDI_MAPPED_SUBRESOURCE *mapped)
{
    AV_SCOPE("D3d11Device::resource_map");
    map(resource, sub, type, flags, mapped);
}

VOID D3d11Device::resource_unmap(D3D10DDI_HRESOURCE resource, UINT sub)
{
    AV_SCOPE("D3d11Device::resource_unmap");
    unmap(resource, sub);
}

VOID D3d11Device::staging_resource_map(D3D10DDI_HRESOURCE resource, UINT sub, D3D10_DDI_MAP type, UINT flags,
                                       D3D10DDI_MAPPED_SUBRESOURCE *mapped)
{
    AV_SCOPE("D3d11Device::staging_resource_map");
    map(resource, sub, type, flags, mapped);
}

VOID D3d11Device::staging_resource_unmap(D3D10DDI_HRESOURCE resource, UINT sub)
{
    AV_SCOPE("D3d11Device::staging_resource_unmap");
    unmap(resource, sub);
}

VOID D3d11Device::dynamic_ia_buffer_map_no_overwrite(D3D10DDI_HRESOURCE resource, UINT sub, D3D10_DDI_MAP type,
                                                     UINT flags, D3D10DDI_MAPPED_SUBRESOURCE *mapped)
{
    AV_SCOPE("D3d11Device::dynamic_ia_buffer_map_no_overwrite");
    map(resource, sub, type, flags, mapped);
}

VOID D3d11Device::dynamic_ia_buffer_map_discard(D3D10DDI_HRESOURCE resource, UINT sub, D3D10_DDI_MAP type, UINT flags,
                                                D3D10DDI_MAPPED_SUBRESOURCE *mapped)
{
    AV_SCOPE("D3d11Device::dynamic_ia_buffer_map_discard");
    map(resource, sub, type, flags, mapped);
}

VOID D3d11Device::dynamic_ia_buffer_unmap(D3D10DDI_HRESOURCE resource, UINT sub)
{
    AV_SCOPE("D3d11Device::dynamic_ia_buffer_unmap");
    unmap(resource, sub);
}

VOID D3d11Device::dynamic_constant_buffer_map_discard(D3D10DDI_HRESOURCE resource, UINT sub, D3D10_DDI_MAP type,
                                                      UINT flags, D3D10DDI_MAPPED_SUBRESOURCE *mapped)
{
    AV_SCOPE("D3d11Device::dynamic_constant_buffer_map_discard");
    map(resource, sub, type, flags, mapped);
}

VOID D3d11Device::dynamic_constant_buffer_map_no_overwrite(D3D10DDI_HRESOURCE resource, UINT sub, D3D10_DDI_MAP type,
                                                           UINT flags, D3D10DDI_MAPPED_SUBRESOURCE *mapped)
{
    AV_SCOPE("D3d11Device::dynamic_constant_buffer_map_no_overwrite");
    map(resource, sub, type, flags, mapped);
}

VOID D3d11Device::dynamic_constant_buffer_unmap(D3D10DDI_HRESOURCE resource, UINT sub)
{
    AV_SCOPE("D3d11Device::dynamic_constant_buffer_unmap");
    unmap(resource, sub);
}

VOID D3d11Device::dynamic_resource_map_discard(D3D10DDI_HRESOURCE resource, UINT sub, D3D10_DDI_MAP type, UINT flags,
                                               D3D10DDI_MAPPED_SUBRESOURCE *mapped)
{
    AV_SCOPE("D3d11Device::dynamic_resource_map_discard");
    map(resource, sub, type, flags, mapped);
}

VOID D3d11Device::dynamic_resource_unmap(D3D10DDI_HRESOURCE resource, UINT sub)
{
    AV_SCOPE("D3d11Device::dynamic_resource_unmap");
    unmap(resource, sub);
}

BOOL D3d11Device::resource_is_staging_busy(D3D10DDI_HRESOURCE handle)
{
    AV_SCOPE("D3d11Device::resource_is_staging_busy");
    return staging_pending(record(handle)) ? TRUE : FALSE;
}

VOID D3d11Device::resource_update_subresource_up(D3D10DDI_HRESOURCE handle, UINT subresource, const D3D10_DDI_BOX *box,
                                                 const void *data, UINT row_pitch, UINT depth_pitch, UINT flags)
{
    AV_SCOPE("D3d11Device::resource_update_subresource_up");
    const ResourceRecord &resource = record(handle);
    upload(resource, subresource, box, data, row_pitch, depth_pitch, flags);
}

VOID D3d11Device::default_constant_buffer_update_subresource_up(D3D10DDI_HRESOURCE handle, UINT subresource,
                                                                const D3D10_DDI_BOX *box, const void *data,
                                                                UINT row_pitch, UINT depth_pitch, UINT flags)
{
    AV_SCOPE("D3d11Device::default_constant_buffer_update_subresource_up");
    resource_update_subresource_up(handle, subresource, box, data, row_pitch, depth_pitch, flags);
}

bool D3d11Device::place_on_slice(ResourceRecord &resource, size_t bytes)
{
    AV_SCOPE("D3d11Device::place_on_slice");
    if (resource.dimension != D3D10DDIRESOURCE_BUFFER || (resource.cpu_access & D3D10_DDI_CPU_ACCESS_WRITE) == 0u ||
        !slices_.place(bytes, resource.slice))
        return false;
    resource.on_slice = 1u;
    resource.shadow = slices_.view(resource.slice);
    return true;
}

bool D3d11Device::rename_slice(ResourceRecord &resource)
{
    AV_SCOPE("D3d11Device::rename_slice");
    if (!slices_.rename(resource.shadow_bytes, resource.slice)) return false;
    resource.shadow = slices_.view(resource.slice);
    return bind_slice(resource);
}

bool D3d11Device::leave_immediate_slice(const ResourceRecord &resource)
{
    AV_SCOPE("D3d11Device::leave_immediate_slice");
    ResourceRecord *const immediate = resource.immediate;
    if (immediate == nullptr) return true;
    const d3d::DeviceCall<D3d11Device> parent_call(*parent_);
    if (immediate->on_slice == 0u) return true;
    return parent_->leave_slice_for_copies(*immediate);
}

bool D3d11Device::own_shadow(ResourceRecord &resource)
{
    AV_SCOPE("D3d11Device::own_shadow");
    bool     watched = false;
    uint8_t *shadow = resource.dimension == D3D10DDIRESOURCE_BUFFER
                          ? shadows_.allocate(resource.shadow_bytes, watched)
                          : static_cast<uint8_t *>(memory_.allocate(resource.shadow_bytes, Pool::paged));
    if (shadow == nullptr) return false;
    if (resource.on_slice != 0u) {
        resource.slice = icd::StreamMemory::Slice{0u, 0u};
        resource.on_slice = 0u;
    }
    resource.shadow = shadow;
    resource.shadow_watched = watched ? 1u : 0u;
    resource.shadow_local = 1u;
    return true;
}

void D3d11Device::forget_copy(ResourceRecord &resource)
{
    AV_SCOPE("D3d11Device::forget_copy");
    forget_maps(resource.stamp.id());
    if (resource.shadow_local != 0u) shadows_.release(resource.shadow, resource.shadow_watched != 0u);
    resource = ResourceRecord{};
}

bool D3d11Device::leave_slice_for_copies(ResourceRecord &resource)
{
    AV_SCOPE("D3d11Device::leave_slice_for_copies");
    bool     watched = false;
    uint8_t *shadow = shadows_.allocate(resource.shadow_bytes, watched);
    if (shadow == nullptr) return false;
    __builtin_memcpy(shadow, resource.shadow, resource.shadow_bytes);
    if (watched) shadows_.forget_writes(shadow, resource.shadow_bytes);
    if (!detach_slice(resource)) {
        shadows_.release(shadow, watched);
        return false;
    }
    leave_slice(resource);
    resource.shadow = shadow;
    resource.shadow_watched = watched ? 1u : 0u;
    return true;
}

bool D3d11Device::bind_slice(const ResourceRecord &resource)
{
    AV_SCOPE("D3d11Device::bind_slice");
    return d3dproto::av_d3d_BindBufferSlice(wire(), resource.stamp.id(), slices_.memory(resource.slice),
                                            slices_.offset_in_block(resource.slice), resource.slice.bytes_);
}

bool D3d11Device::detach_slice(const ResourceRecord &resource)
{
    AV_SCOPE("D3d11Device::detach_slice");
    return d3dproto::av_d3d_BindBufferSlice(wire(), resource.stamp.id(), 0u, 0u, 0u);
}

void D3d11Device::leave_slice(ResourceRecord &resource)
{
    AV_SCOPE("D3d11Device::leave_slice");
    slices_.leave(resource.slice);
    resource.on_slice = 0u;
    resource.shadow = nullptr;
}

}
