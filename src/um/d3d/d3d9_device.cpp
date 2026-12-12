#include "um/d3d/d3d9_device.hpp"

#include "core/platform/block_source.hpp"
#include "core/log/log_line.hpp"
#include "core/trace/function_scope.hpp"
#include "core/log/keyed_log.hpp"
#include "icd/common/pieces.hpp"
#include "icd/d3d/d3d9_state_set_type.hpp"
#include "icd/d3d/hresult.hpp"
#include "icd/d3d/session_refusal.hpp"
#include "icd/d3d/vcache_info.hpp"
#include "proto/resources/host_memory_request.hpp"
#include "proto/generated/d3d9/d3d9_dispatch_client.h"
#include "um/d3d/d3d9_host_caps.hpp"
#include "proto/d3d/buffer_slice_support.hpp"
#include "proto/d3d/resource_footprint.hpp"
#include "um/d3d/d3d_session.hpp"

#include <string.h>

namespace av::d3d9 {

using d3d::D3d9StateEntry;
using Kind = d3d::D3d9StateEntry::Kind;

namespace {

constexpr uint32_t stage_vertex = 0u;
constexpr uint32_t vertex_ring_bytes = 4u << 20u;
constexpr uint32_t index_ring_bytes = 1u << 20u;
constexpr HRESULT  out_of_video_memory = static_cast<HRESULT>(0x8876017cu);
constexpr uint32_t stage_pixel = 1u;
constexpr uint32_t components = 4u;
constexpr UINT stateset_begin = 0u;
constexpr UINT stateset_end = 1u;
constexpr UINT stateset_delete = 2u;
constexpr UINT stateset_execute = 3u;
constexpr UINT stateset_capture = 4u;
constexpr UINT stateset_create = 5u;
constexpr uint32_t issue_end = 0x1u;
constexpr uint32_t issue_begin = 0x2u;
constexpr uint32_t get_data_flush = 0x1u;

static_assert(sizeof(D3DDDIDEVINFO_VCACHE) == d3d::VcacheInfo::bytes, "the VCACHE answer is the DDI's structure");

uint32_t query_bytes(D3DDDIQUERYTYPE type)
{
    AV_SCOPE("query_bytes");
    switch (type) {
    case D3DDDIQUERYTYPE_VCACHE: return sizeof(D3DDDIDEVINFO_VCACHE);
    case D3DDDIQUERYTYPE_TIMESTAMP:
    case D3DDDIQUERYTYPE_TIMESTAMPFREQ: return sizeof(UINT64);
    default: return sizeof(DWORD);
    }
}

}

D3d9Device::D3d9Device(d3d::D3dSession &session, BlockSource &memory, KeyedLog &log, const D3d9HostCaps &caps,
                       d3d::UmdAdapter &adapter, d3d::D3dCallTrace &trace)
    : session_(session), memory_(memory), lines_(log), refused_(lines_), loss_(lines_), caps_(caps), adapter_(adapter), caller_(), call_mutex_(), lock_(call_mutex_, caller_), channel_(),
      present_order_(), lane_(), lender_(session), resources_(memory), queries_(memory), blocks_(memory), recording_(nullptr), batch_(), shadow_(),
      callbacks_{}, kernel_(), clock_(), allocations_(kernel_, lines_, clock_), context_(nullptr), viewport_{}, z_range_{0.0f, 1.0f}, scissor_{},
      scissor_set_(false), streams_{}, bound_{}, indices_(nullptr), index_stride_(0u), user_indices_(nullptr),
      user_index_bytes_(0u), bound_indices_(0u), vertex_ring_(vertex_ring_bytes), index16_ring_(index_ring_bytes), index32_ring_(index_ring_bytes),
      readback_(nullptr), readback_bytes_(0u), trace_(trace), context_number_(trace.number_context()),
      call_began_(0u), busy_(0u), calls_(0u), draws_{}, rebased_(0u), null_shaders_(0u), written_(0u), slices_(),
      device_leased_(0u)
{
    AV_SCOPE("D3d9Device::D3d9Device");
}

D3d9Device::~D3d9Device()
{
    AV_SCOPE("D3d9Device::~D3d9Device");
    const auto any = [](const D3d9Resource &) { return true; };
    for (D3d9Resource *left = resources_.find_if(any); left != nullptr; left = resources_.find_if(any)) {
        release_resource(*left);
        static_cast<void>(resources_.destroy(left));
    }
    const bool joined = channel_.constructed();
    if (joined) {
        const d3d::D3d9UploadRing *const rings[] = {&vertex_ring_, &index16_ring_, &index32_ring_};
        for (const d3d::D3d9UploadRing *ring : rings) {
            if (ring->id() == 0u) continue;
            static_cast<void>(d3d9proto::av_d3d9_Destroy9(wire(), ring->id()));
            uint64_t leased = ResourceFootprint(ring->bytes(), 0u).bytes();
            give_lease(leased);
        }
        static_cast<void>(channel_.object().close9());
        give_lease(device_leased_);
        static_cast<void>(channel_.object().flush());
        channel_.destroy();
    }
    if (readback_ != nullptr) memory_.release(readback_);
    if (present_order_.constructed()) present_order_.destroy();
    if (lane_.constructed()) lane_.destroy();
    if (joined) session_.leave();
    kernel_.destroy_context(context_);
}

HRESULT D3d9Device::initialize(uint32_t kmt_adapter, const D3DDDIARG_CREATEDEVICE &create)
{
    AV_SCOPE("D3d9Device::initialize");
    trace("device", static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this)), create.Version, create.Flags.Value,
          static_cast<uint32_t>(clock_.microseconds() / 1000u));
    if (create.pCallbacks == nullptr || create.pDeviceFuncs == nullptr) return E_INVALIDARG;
    callbacks_ = *create.pCallbacks;
    kernel_.bind(&callbacks_, create.hDevice);
    lender_.bind(&callbacks_, create.hDevice);
    const HRESULT context = allocations_.make_context(context_, session_.packet_node(kmt_adapter));
    if (FAILED(context)) return context;
    const HRESULT joined = session_.join(kmt_adapter);
    if (FAILED(joined)) return joined;
    static_cast<void>(lane_.construct(kernel_.callbacks(), kernel_.runtime(), context_, session_, lines_));
    static_cast<void>(channel_.construct(session_.stream(), session_.lock(), session_.next_id()));
    static_cast<void>(present_order_.construct(kernel_.callbacks(), kernel_.runtime(), context_, session_.transport(), lines_,
                                               lane_.object(), channel_.object()));
    uint32_t hresult = 1u;
    const bool leased = lease(ResourceFootprint::direct3d9_device_bytes);
    if (leased) device_leased_ = ResourceFootprint::direct3d9_device_bytes;
    if (!leased || !channel_.object().open9(hresult) || hresult != 0u) {
        lines_.write(leased ? "the host made no Direct3D 9 device" : "a Direct3D 9 device is past what the host can lease");
        give_lease(device_leased_);
        channel_.destroy();
        present_order_.destroy();
        lane_.destroy();
        const bool exhausted = session_.exhausted();
        session_.leave();
        return leased ? d3d::SessionRefusal(exhausted).for_d3d() : out_of_video_memory;
    }
    uint32_t sliced = 0u;
    const bool asked = d3d9proto::av_d3d9_QueryDeviceSlices9(wire(), &sliced);
    if (asked && sliced == static_cast<uint32_t>(BufferSliceSupport::direct3d9))
        slices_.own(session_.shared_memory().stream(HostMemoryRequest::Kind::upload));
    else
        lines_.write("the host cannot draw this Direct3D 9 device's buffers from slices: they are copied");
    return S_OK;
}

d3d::UmdAdapter &D3d9Device::adapter() const
{
    AV_SCOPE("D3d9Device::adapter");
    return adapter_;
}

const D3d9HostCaps &D3d9Device::caps() const
{
    AV_SCOPE("D3d9Device::caps");
    return caps_;
}

void D3d9Device::lock_calls()
{
    AV_SCOPE("D3d9Device::lock_calls");
    lock_.acquire();
    if (trace_.on()) call_began_ = clock_.microseconds();
}

void D3d9Device::unlock_calls()
{
    AV_SCOPE("D3d9Device::unlock_calls");
    if (trace_.on() && call_began_ != 0u) {
        busy_ += clock_.microseconds() - call_began_;
        calls_++;
    }
    lock_.release();
}

d3d::D3dDeviceChannel &D3d9Device::wire()
{
    AV_SCOPE("D3d9Device::wire");
    return channel_.object();
}

uint32_t D3d9Device::next_id()
{
    AV_SCOPE("D3d9Device::next_id");
    return session_.next_id();
}

D3d9Resource *D3d9Device::resource(HANDLE handle) const
{
    AV_SCOPE("D3d9Device::resource");
    return handle != nullptr ? resources_.find(handle) : nullptr;
}

void D3d9Device::trace(const char *call, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    AV_SCOPE("D3d9Device::trace");
    trace_.call(context_number_, call, a, b, c, d);
}

void D3d9Device::note_failure(const char *call, uint32_t hresult)
{
    AV_SCOPE("D3d9Device::note_failure");
    constexpr uint32_t still_drawing = 0x8876021Cu;
    if (hresult != still_drawing) refused_.failed(call, static_cast<int32_t>(hresult));
}

void D3d9Device::trace_wait(const char *call, uint64_t started, uint32_t detail)
{
    AV_SCOPE("D3d9Device::trace_wait");
    constexpr uint64_t worth_noting = 2000u;
    if (!trace_.on()) return;
    const uint64_t now = clock_.microseconds();
    const uint64_t took = now - started;
    if (took >= worth_noting) trace(call, static_cast<uint32_t>(took), detail, static_cast<uint32_t>(now / 1000u), 0u);
}

uint32_t D3d9Device::id_of(HANDLE handle) const
{
    AV_SCOPE("D3d9Device::id_of");
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(handle));
}

HANDLE D3d9Device::handle_of(uint32_t id) const
{
    AV_SCOPE("D3d9Device::handle_of");
    return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(id));
}

HRESULT D3d9Device::lost(const char *call)
{
    AV_SCOPE("D3d9Device::lost");
    loss_.lose(session_.fault_code());
    static_cast<void>(loss_.refuses(call));
    return D3DDDIERR_DEVICEREMOVED;
}

// A host that refuses a read Direct3D 9 allows disagrees with the guest about the surface: a driver bug the application
// is told of as one, with its device lost from then on, rather than handed contents nobody read.
HRESULT D3d9Device::internal_error(const char *call, uint32_t host)
{
    AV_SCOPE("D3d9Device::internal_error");
    LogLine(lines_).text("a Direct3D 9 read the host answered ").hex(host, 8u).text(" in ").text(call).write();
    static_cast<void>(lost(call));
    return static_cast<HRESULT>(d3d::hr_d3d9_driver_internal_error);
}

void D3d9Device::not_implemented(const char *call)
{
    AV_SCOPE("D3d9Device::not_implemented");
    refused_.unserved(call);
}


bool D3d9Device::send_states()
{
    AV_SCOPE("D3d9Device::send_states");
    if (!batch_.pending()) return true;
    const bool sent =
        send_pieces(d3d9proto::av_d3d9_SetRenderStates9, batch_.render_count(), batch_.render_values(),
                    render_piece) &&
        send_pieces(d3d9proto::av_d3d9_SetSamplerStates9, batch_.sampler_count(), batch_.sampler_values(),
                    stage_piece) &&
        send_pieces(d3d9proto::av_d3d9_SetTextureStageStates9, batch_.stage_count(), batch_.stage_values(),
                    stage_piece);
    batch_.taken();
    return sent;
}

bool D3d9Device::send_pieces(StatesCommand send, uint32_t count, const uint32_t *values, uint32_t piece)
{
    AV_SCOPE("D3d9Device::send_pieces");
    icd::Pieces pieces(count, piece);
    while (pieces.next())
        if (!send(wire(), static_cast<uint32_t>(pieces.count()), values + pieces.offset())) return false;
    return true;
}

bool D3d9Device::recorded(const D3d9StateEntry &entry)
{
    AV_SCOPE("D3d9Device::recorded");
    if (recording_ == nullptr) {
        static_cast<void>(shadow_.set(entry));
        return false;
    }
    if (recording_->record(entry) != Status::ok) lines_.write("a Direct3D 9 state block has no room");
    return true;
}

HRESULT D3d9Device::set_render_state(const D3DDDIARG_RENDERSTATE *args)
{
    AV_SCOPE("D3d9Device::set_render_state");
    const uint32_t value = args->Value;
    if (recorded(D3d9StateEntry(Kind::render, static_cast<uint32_t>(args->State), 0u, &value, 1u))) return S_OK;
    batch_.render_state(static_cast<uint32_t>(args->State), value);
    return S_OK;
}

HRESULT D3d9Device::set_texture_stage_state(const D3DDDIARG_TEXTURESTAGESTATE *args)
{
    AV_SCOPE("D3d9Device::set_texture_stage_state");
    const uint32_t value = args->Value;
    if (recorded(D3d9StateEntry(Kind::stage, args->Stage, static_cast<uint32_t>(args->State), &value, 1u)))
        return S_OK;
    batch_.stage_state(args->Stage, static_cast<uint32_t>(args->State), value);
    return S_OK;
}

HRESULT D3d9Device::set_texture(UINT stage, HANDLE texture)
{
    AV_SCOPE("D3d9Device::set_texture");
    if (recorded(D3d9StateEntry(Kind::texture, stage, texture, 0u, 0u))) return S_OK;
    D3d9Resource *const bound = resource(texture);
    if (bound != nullptr && bound->opened) static_cast<void>(adopt_opened(*bound));
    const uint32_t id = bound != nullptr && bound->kind != D3d9Resource::Kind::system ? bound->id : 0u;
    return d3d9proto::av_d3d9_SetTexture9(wire(), stage, id) ? S_OK : lost(__func__);
}

HRESULT D3d9Device::set_pixel_shader(HANDLE shader)
{
    AV_SCOPE("D3d9Device::set_pixel_shader");
    if (recorded(D3d9StateEntry(Kind::pixel_shader, 0u, shader, 0u, 0u))) return S_OK;
    return d3d9proto::av_d3d9_SetPixelShader9(wire(), id_of(shader)) ? S_OK : lost(__func__);
}

HRESULT D3d9Device::set_vertex_shader_func(HANDLE shader)
{
    AV_SCOPE("D3d9Device::set_vertex_shader_func");
    if (shader == nullptr) null_shaders_++;
    if (recorded(D3d9StateEntry(Kind::vertex_shader, 0u, shader, 0u, 0u))) return S_OK;
    return d3d9proto::av_d3d9_SetVertexShader9(wire(), id_of(shader)) ? S_OK : lost(__func__);
}

HRESULT D3d9Device::set_vertex_shader_decl(HANDLE declaration)
{
    AV_SCOPE("D3d9Device::set_vertex_shader_decl");
    if (recorded(D3d9StateEntry(Kind::declaration, 0u, declaration, 0u, 0u))) return S_OK;
    return d3d9proto::av_d3d9_SetVertexDeclaration9(wire(), id_of(declaration)) ? S_OK : lost(__func__);
}

HRESULT D3d9Device::set_pixel_shader_const(const D3DDDIARG_SETPIXELSHADERCONST *args, const FLOAT *values)
{
    AV_SCOPE("D3d9Device::set_pixel_shader_const");
    bool kept = false;
    for (UINT index = 0u; index < args->Count; index++)
        kept = recorded(D3d9StateEntry(Kind::constant_f, stage_pixel, args->Register + index,
                                       reinterpret_cast<const uint32_t *>(values + index * components), components));
    if (kept) return S_OK;
    return d3d9proto::av_d3d9_SetConstantsF9(wire(), stage_pixel, args->Register, args->Count * components, values)
               ? S_OK
               : lost(__func__);
}

HRESULT D3d9Device::set_vertex_shader_const(const D3DDDIARG_SETVERTEXSHADERCONST *args, const void *values)
{
    AV_SCOPE("D3d9Device::set_vertex_shader_const");
    const auto *const floats = static_cast<const FLOAT *>(values);
    bool              kept = false;
    for (UINT index = 0u; index < args->Count; index++)
        kept = recorded(D3d9StateEntry(Kind::constant_f, stage_vertex, args->Register + index,
                                       reinterpret_cast<const uint32_t *>(floats + index * components), components));
    if (kept) return S_OK;
    return d3d9proto::av_d3d9_SetConstantsF9(wire(), stage_vertex, args->Register, args->Count * components, floats)
               ? S_OK
               : lost(__func__);
}

HRESULT D3d9Device::set_vertex_shader_const_i(const D3DDDIARG_SETVERTEXSHADERCONSTI *args, const INT *values)
{
    AV_SCOPE("D3d9Device::set_vertex_shader_const_i");
    bool kept = false;
    for (UINT index = 0u; index < args->Count; index++)
        kept = recorded(D3d9StateEntry(Kind::constant_i, stage_vertex, args->Register + index,
                                       reinterpret_cast<const uint32_t *>(values + index * components), components));
    if (kept) return S_OK;
    return d3d9proto::av_d3d9_SetConstantsI9(wire(), stage_vertex, args->Register, args->Count * components,
                                             reinterpret_cast<const int32_t *>(values))
               ? S_OK
               : lost(__func__);
}

HRESULT D3d9Device::set_pixel_shader_const_i(const D3DDDIARG_SETPIXELSHADERCONSTI *args, const INT *values)
{
    AV_SCOPE("D3d9Device::set_pixel_shader_const_i");
    bool kept = false;
    for (UINT index = 0u; index < args->Count; index++)
        kept = recorded(D3d9StateEntry(Kind::constant_i, stage_pixel, args->Register + index,
                                       reinterpret_cast<const uint32_t *>(values + index * components), components));
    if (kept) return S_OK;
    return d3d9proto::av_d3d9_SetConstantsI9(wire(), stage_pixel, args->Register, args->Count * components,
                                             reinterpret_cast<const int32_t *>(values))
               ? S_OK
               : lost(__func__);
}

HRESULT D3d9Device::set_vertex_shader_const_b(const D3DDDIARG_SETVERTEXSHADERCONSTB *args, const BOOL *values)
{
    AV_SCOPE("D3d9Device::set_vertex_shader_const_b");
    bool kept = false;
    for (UINT index = 0u; index < args->Count; index++)
        kept = recorded(D3d9StateEntry(Kind::constant_b, stage_vertex, args->Register + index,
                                       reinterpret_cast<const uint32_t *>(values + index), 1u));
    if (kept) return S_OK;
    return d3d9proto::av_d3d9_SetConstantsB9(wire(), stage_vertex, args->Register, args->Count,
                                             reinterpret_cast<const uint32_t *>(values))
               ? S_OK
               : lost(__func__);
}

HRESULT D3d9Device::set_pixel_shader_const_b(const D3DDDIARG_SETPIXELSHADERCONSTB *args, const BOOL *values)
{
    AV_SCOPE("D3d9Device::set_pixel_shader_const_b");
    bool kept = false;
    for (UINT index = 0u; index < args->Count; index++)
        kept = recorded(D3d9StateEntry(Kind::constant_b, stage_pixel, args->Register + index,
                                       reinterpret_cast<const uint32_t *>(values + index), 1u));
    if (kept) return S_OK;
    return d3d9proto::av_d3d9_SetConstantsB9(wire(), stage_pixel, args->Register, args->Count,
                                             reinterpret_cast<const uint32_t *>(values))
               ? S_OK
               : lost(__func__);
}

HRESULT D3d9Device::set_stream_source(const D3DDDIARG_SETSTREAMSOURCE *args)
{
    AV_SCOPE("D3d9Device::set_stream_source");
    if (args->Stream >= streams) return E_INVALIDARG;
    if (recorded(D3d9StateEntry(Kind::stream, args->Stream, args->hVertexBuffer, args->Offset, args->Stride)))
        return S_OK;
    streams_[args->Stream] = Stream{resource(args->hVertexBuffer), nullptr, args->Offset, args->Stride};
    return S_OK;
}

HRESULT D3d9Device::set_stream_source_um(const D3DDDIARG_SETSTREAMSOURCEUM *args, const void *data)
{
    AV_SCOPE("D3d9Device::set_stream_source_um");
    if (args->Stream >= streams) return E_INVALIDARG;
    streams_[args->Stream] = Stream{nullptr, data, 0u, args->Stride};
    return S_OK;
}

HRESULT D3d9Device::set_indices(const D3DDDIARG_SETINDICES *args)
{
    AV_SCOPE("D3d9Device::set_indices");
    if (recorded(D3d9StateEntry(Kind::indices, 0u, args->hIndexBuffer, args->Stride, 0u))) return S_OK;
    indices_ = resource(args->hIndexBuffer);
    index_stride_ = args->Stride;
    user_indices_ = nullptr;
    return S_OK;
}

HRESULT D3d9Device::set_indices_um(UINT index_bytes, const void *data)
{
    AV_SCOPE("D3d9Device::set_indices_um");
    user_indices_ = data;
    user_index_bytes_ = index_bytes;
    return S_OK;
}

HRESULT D3d9Device::set_stream_source_freq(const D3DDDIARG_SETSTREAMSOURCEFREQ *args)
{
    AV_SCOPE("D3d9Device::set_stream_source_freq");
    return d3d9proto::av_d3d9_SetStreamSourceFreq9(wire(), args->Stream, args->Divider) ? S_OK : lost(__func__);
}

HRESULT D3d9Device::set_viewport(const D3DDDIARG_VIEWPORTINFO *args)
{
    AV_SCOPE("D3d9Device::set_viewport");
    const uint32_t words[4] = {args->X, args->Y, args->Width, args->Height};
    if (recorded(D3d9StateEntry(Kind::viewport, 0u, 0u, words, 4u))) return S_OK;
    viewport_ = *args;
    trace("viewport", args->X, args->Y, args->Width, args->Height);
    return send_viewport();
}

HRESULT D3d9Device::set_z_range(const D3DDDIARG_ZRANGE *args)
{
    AV_SCOPE("D3d9Device::set_z_range");
    if (recorded(D3d9StateEntry(Kind::z_range, 0u, 0u, reinterpret_cast<const uint32_t *>(args), 2u))) return S_OK;
    z_range_ = *args;
    return send_viewport();
}

HRESULT D3d9Device::send_viewport()
{
    AV_SCOPE("D3d9Device::send_viewport");
    const d3d9proto::Viewport viewport = {viewport_.X, viewport_.Y, viewport_.Width, viewport_.Height, z_range_.MinZ,
                                          z_range_.MaxZ};
    return d3d9proto::av_d3d9_SetViewport9(wire(), viewport) ? S_OK : lost(__func__);
}

HRESULT D3d9Device::set_scissor_rect(const RECT *rect)
{
    AV_SCOPE("D3d9Device::set_scissor_rect");
    if (recorded(D3d9StateEntry(Kind::scissor, 0u, 0u, reinterpret_cast<const uint32_t *>(rect), 4u))) return S_OK;
    scissor_ = *rect;
    scissor_set_ = true;
    trace("scissor", static_cast<uint32_t>(rect->left), static_cast<uint32_t>(rect->top),
          static_cast<uint32_t>(rect->right), static_cast<uint32_t>(rect->bottom));
    return send_scissor();
}

HRESULT D3d9Device::send_scissor()
{
    AV_SCOPE("D3d9Device::send_scissor");
    if (!scissor_set_) return S_OK;
    const d3d9proto::Rect rect = {scissor_.left, scissor_.top, scissor_.right, scissor_.bottom};
    return d3d9proto::av_d3d9_SetScissorRect9(wire(), rect) ? S_OK : lost(__func__);
}

HRESULT D3d9Device::set_clip_plane(const D3DDDIARG_SETCLIPPLANE *args)
{
    AV_SCOPE("D3d9Device::set_clip_plane");
    if (recorded(D3d9StateEntry(Kind::clip_plane, args->Index, 0u, reinterpret_cast<const uint32_t *>(args->Plane),
                                components)))
        return S_OK;
    return d3d9proto::av_d3d9_SetClipPlane9(wire(), args->Index, components, args->Plane) ? S_OK : lost(__func__);
}

HRESULT D3d9Device::set_render_target(const D3DDDIARG_SETRENDERTARGET *args)
{
    AV_SCOPE("D3d9Device::set_render_target");
    if (args->RenderTargetIndex >= render_targets) return E_INVALIDARG;
    uint32_t                  id = 0u, subresource = 0u;
    D3d9Resource *const target = resource(args->hRenderTarget);
    if (target != nullptr && !(target->opened && adopt_opened(*target)) &&
        refuses_opened(*target, "a Direct3D 9 render target that is an opened surface"))
        return E_NOTIMPL;
    if (target != nullptr && !surface_of(*target, args->SubResourceIndex, id, subresource)) return E_INVALIDARG;
    trace("target", args->RenderTargetIndex, id, target != nullptr ? target->subresources[args->SubResourceIndex].width : 0u,
          target != nullptr ? target->subresources[args->SubResourceIndex].height : 0u);
    if (!send_states() || !d3d9proto::av_d3d9_SetRenderTarget9(wire(), args->RenderTargetIndex, id, subresource))
        return lost(__func__);
    const HRESULT viewport = send_viewport();
    return FAILED(viewport) ? viewport : send_scissor();
}

HRESULT D3d9Device::set_depth_stencil(const D3DDDIARG_SETDEPTHSTENCIL *args)
{
    AV_SCOPE("D3d9Device::set_depth_stencil");
    uint32_t                  id = 0u, subresource = 0u;
    const D3d9Resource *const target = resource(args->hZBuffer);
    if (target != nullptr && refuses_opened(*target, "a Direct3D 9 depth buffer that is an opened surface"))
        return E_NOTIMPL;
    if (target != nullptr && !surface_of(*target, 0u, id, subresource)) return E_INVALIDARG;
    trace("depth", id, target != nullptr ? target->subresources[0].width : 0u,
          target != nullptr ? target->subresources[0].height : 0u, 0u);
    return d3d9proto::av_d3d9_SetDepthStencil9(wire(), id, subresource) ? S_OK : lost(__func__);
}


HRESULT D3d9Device::create_vertex_shader_func(D3DDDIARG_CREATEVERTEXSHADERFUNC *args, const UINT *code)
{
    AV_SCOPE("D3d9Device::create_vertex_shader_func");
    const uint32_t id = next_id();
    if (!d3d9proto::av_d3d9_CreateVertexShader9(wire(), id, reinterpret_cast<const uint8_t *>(code), args->Size))
        return lost(__func__);
    args->ShaderHandle = handle_of(id);
    return S_OK;
}

HRESULT D3d9Device::delete_vertex_shader_func(HANDLE shader)
{
    AV_SCOPE("D3d9Device::delete_vertex_shader_func");
    return d3d9proto::av_d3d9_Destroy9(wire(), id_of(shader)) ? S_OK : lost(__func__);
}

HRESULT D3d9Device::create_pixel_shader(D3DDDIARG_CREATEPIXELSHADER *args, const UINT *code)
{
    AV_SCOPE("D3d9Device::create_pixel_shader");
    const uint32_t id = next_id();
    if (!d3d9proto::av_d3d9_CreatePixelShader9(wire(), id, reinterpret_cast<const uint8_t *>(code), args->CodeSize))
        return lost(__func__);
    args->ShaderHandle = handle_of(id);
    return S_OK;
}

HRESULT D3d9Device::delete_pixel_shader(HANDLE shader)
{
    AV_SCOPE("D3d9Device::delete_pixel_shader");
    return d3d9proto::av_d3d9_Destroy9(wire(), id_of(shader)) ? S_OK : lost(__func__);
}

HRESULT D3d9Device::create_vertex_shader_decl(D3DDDIARG_CREATEVERTEXSHADERDECL *args,
                                              const D3DDDIVERTEXELEMENT *elements)
{
    AV_SCOPE("D3d9Device::create_vertex_shader_decl");
    constexpr uint32_t most = 64u;
    constexpr WORD     end_stream = 0xffu;
    d3d9proto::VertexElement list[most] = {};
    uint32_t                 count = 0u;
    for (UINT index = 0u; index < args->NumVertexElements && elements[index].Stream != end_stream; index++) {
        if (count == most) return E_INVALIDARG;
        const D3DDDIVERTEXELEMENT &element = elements[index];
        list[count++] = d3d9proto::VertexElement{element.Stream, element.Offset, element.Type, element.Method,
                                                 element.Usage,  element.UsageIndex};
    }
    const uint32_t id = next_id();
    if (!d3d9proto::av_d3d9_CreateVertexDeclaration9(wire(), id, count, list)) return lost(__func__);
    args->ShaderHandle = handle_of(id);
    return S_OK;
}

HRESULT D3d9Device::delete_vertex_shader_decl(HANDLE declaration)
{
    AV_SCOPE("D3d9Device::delete_vertex_shader_decl");
    return d3d9proto::av_d3d9_Destroy9(wire(), id_of(declaration)) ? S_OK : lost(__func__);
}


HRESULT D3d9Device::create_query(D3DDDIARG_CREATEQUERY *args)
{
    AV_SCOPE("D3d9Device::create_query");
    D3d9Query *made = nullptr;
    if (queries_.create(made) != Status::ok) return E_OUTOFMEMORY;
    const bool local = args->QueryType == D3DDDIQUERYTYPE_VCACHE;
    *made = D3d9Query{local ? 0u : next_id(), args->QueryType, query_bytes(args->QueryType), local};
    if (!local && !d3d9proto::av_d3d9_CreateQuery9(wire(), made->id, static_cast<uint32_t>(args->QueryType))) {
        static_cast<void>(queries_.destroy(made));
        return lost(__func__);
    }
    args->hQuery = made;
    return S_OK;
}

HRESULT D3d9Device::destroy_query(const HANDLE handle)
{
    AV_SCOPE("D3d9Device::destroy_query");
    D3d9Query *const query = queries_.find(handle);
    if (query == nullptr) return E_INVALIDARG;
    const bool sent = query->local || d3d9proto::av_d3d9_Destroy9(wire(), query->id);
    static_cast<void>(queries_.destroy(query));
    return sent ? S_OK : lost(__func__);
}

HRESULT D3d9Device::issue_query(const D3DDDIARG_ISSUEQUERY *args)
{
    AV_SCOPE("D3d9Device::issue_query");
    const D3d9Query *const query = queries_.find(args->hQuery);
    if (query == nullptr) return E_INVALIDARG;
    if (query->local) return S_OK;
    const uint32_t flags = args->Flags.Begin != 0u ? issue_begin : issue_end;
    if (!send_states() || !d3d9proto::av_d3d9_IssueQuery9(wire(), query->id, flags)) return lost(__func__);
    return S_OK;
}

HRESULT D3d9Device::get_query_data(const D3DDDIARG_GETQUERYDATA *args)
{
    AV_SCOPE("D3d9Device::get_query_data");
    const D3d9Query *const query = queries_.find(args->hQuery);
    if (query == nullptr) return E_INVALIDARG;
    if (query->local)
        return args->pData == nullptr || d3d::VcacheInfo().write(args->pData, query->data_bytes) ? S_OK : E_INVALIDARG;
    uint8_t  answer[sizeof(D3DDDIDEVINFO_VCACHE)] = {};
    uint32_t hresult = 1u;
    uint64_t answered = 0u;
    const uint64_t started = clock_.microseconds();
    if (!d3d9proto::av_d3d9_GetQueryData9(wire(), query->id, get_data_flush, &hresult, answer, sizeof(answer),
                                          &answered))
        return lost(__func__);
    trace_wait("wait-query", started, static_cast<uint32_t>(query->type));
    if (hresult != S_OK) return hresult == S_FALSE ? S_FALSE : static_cast<HRESULT>(hresult);
    if (args->pData != nullptr && answered >= query->data_bytes) memcpy(args->pData, answer, query->data_bytes);
    return S_OK;
}


HRESULT D3d9Device::apply(const D3d9StateEntry &entry)
{
    AV_SCOPE("D3d9Device::apply");
    const uint32_t *const value = entry.value();
    switch (entry.kind()) {
    case Kind::render: {
        const D3DDDIARG_RENDERSTATE args = {static_cast<D3DDDIRENDERSTATETYPE>(entry.a()), value[0]};
        return set_render_state(&args);
    }
    case Kind::stage: {
        const D3DDDIARG_TEXTURESTAGESTATE args = {entry.a(), static_cast<D3DDDITEXTURESTAGESTATETYPE>(entry.b()),
                                                  value[0]};
        return set_texture_stage_state(&args);
    }
    case Kind::texture: return set_texture(entry.a(), entry.handle());
    case Kind::vertex_shader: return set_vertex_shader_func(entry.handle());
    case Kind::pixel_shader: return set_pixel_shader(entry.handle());
    case Kind::declaration: return set_vertex_shader_decl(entry.handle());
    case Kind::constant_f:
    case Kind::constant_i:
    case Kind::constant_b: return apply_constant(entry);
    case Kind::stream: {
        const D3DDDIARG_SETSTREAMSOURCE args = {entry.a(), entry.handle(), value[2], value[3]};
        return set_stream_source(&args);
    }
    case Kind::indices: {
        const D3DDDIARG_SETINDICES args = {entry.handle(), value[2]};
        return set_indices(&args);
    }
    case Kind::viewport: {
        const D3DDDIARG_VIEWPORTINFO args = {value[0], value[1], value[2], value[3]};
        return set_viewport(&args);
    }
    case Kind::z_range: return set_z_range(reinterpret_cast<const D3DDDIARG_ZRANGE *>(value));
    case Kind::scissor: return set_scissor_rect(reinterpret_cast<const RECT *>(value));
    case Kind::clip_plane: {
        D3DDDIARG_SETCLIPPLANE args = {entry.a(), {}};
        memcpy(args.Plane, value, sizeof(args.Plane));
        return set_clip_plane(&args);
    }
    case Kind::none: break;
    }
    return S_OK;
}

HRESULT D3d9Device::apply_constant(const D3d9StateEntry &entry)
{
    AV_SCOPE("D3d9Device::apply_constant");
    const uint32_t *const value = entry.value();
    const bool            vertex = entry.a() == stage_vertex;
    if (entry.kind() == Kind::constant_f) {
        const D3DDDIARG_SETVERTEXSHADERCONST vertex_args = {entry.b(), 1u};
        const D3DDDIARG_SETPIXELSHADERCONST  pixel_args = {entry.b(), 1u};
        return vertex ? set_vertex_shader_const(&vertex_args, value)
                      : set_pixel_shader_const(&pixel_args, reinterpret_cast<const FLOAT *>(value));
    }
    if (entry.kind() == Kind::constant_i) {
        const D3DDDIARG_SETVERTEXSHADERCONSTI vertex_args = {entry.b(), 1u};
        const D3DDDIARG_SETPIXELSHADERCONSTI  pixel_args = {entry.b(), 1u};
        return vertex ? set_vertex_shader_const_i(&vertex_args, reinterpret_cast<const INT *>(value))
                      : set_pixel_shader_const_i(&pixel_args, reinterpret_cast<const INT *>(value));
    }
    const D3DDDIARG_SETVERTEXSHADERCONSTB vertex_args = {entry.b(), 1u};
    const D3DDDIARG_SETPIXELSHADERCONSTB  pixel_args = {entry.b(), 1u};
    return vertex ? set_vertex_shader_const_b(&vertex_args, reinterpret_cast<const BOOL *>(value))
                  : set_pixel_shader_const_b(&pixel_args, reinterpret_cast<const BOOL *>(value));
}

HRESULT D3d9Device::state_set(D3DDDIARG_STATESET *args)
{
    AV_SCOPE("D3d9Device::state_set");
    d3d::D3d9StateBlock *const named =
        args->Operation == stateset_begin ? nullptr : blocks_.find(static_cast<void *>(args->hStateSet));
    trace("stateset", args->Operation, static_cast<uint32_t>(args->StateBlockType), named != nullptr ? named->count() : 0u,
          recording_ != nullptr ? recording_->count() : 0u);
    switch (args->Operation) {
    case stateset_begin: {
        if (recording_ != nullptr) return E_INVALIDARG;
        d3d::D3d9StateBlock *made = nullptr;
        if (blocks_.create(made, memory_) != Status::ok) return E_OUTOFMEMORY;
        recording_ = made;
        return S_OK;
    }
    case stateset_end:
        if (recording_ == nullptr) return E_INVALIDARG;
        args->hStateSet = recording_;
        recording_ = nullptr;
        return S_OK;
    case stateset_delete:
        if (named == nullptr) return E_INVALIDARG;
        static_cast<void>(blocks_.destroy(named));
        return S_OK;
    case stateset_execute:
        if (named == nullptr) return E_INVALIDARG;
        for (uint32_t index = 0u; index < named->count(); index++) {
            const HRESULT applied = apply(named->at(index));
            if (FAILED(applied)) return applied;
        }
        return S_OK;
    case stateset_capture:
        if (named == nullptr) return E_INVALIDARG;
        named->capture(shadow_);
        return S_OK;
    case stateset_create: return create_state_set(args);
    default: not_implemented("a Direct3D 9 state block operation it has no use for"); return S_OK;
    }
}


// A pure device keeps no state in the runtime, so CreateStateBlock reaches the driver to capture from its own.
HRESULT D3d9Device::create_state_set(D3DDDIARG_STATESET *args)
{
    AV_SCOPE("D3d9Device::create_state_set");
    const d3d::D3d9StateSetType type(static_cast<uint32_t>(args->StateBlockType));
    if (recording_ != nullptr || !type.known()) return E_INVALIDARG;
    d3d::D3d9StateBlock *made = nullptr;
    if (blocks_.create(made, memory_) != Status::ok) return E_OUTOFMEMORY;
    if (shadow_.capture_into(*made, type) != Status::ok) {
        static_cast<void>(blocks_.destroy(made));
        return E_OUTOFMEMORY;
    }
    args->hStateSet = made;
    return S_OK;
}

HRESULT D3d9Device::update_w_info(const D3DDDIARG_WINFO *)
{
    AV_SCOPE("D3d9Device::update_w_info");
    return S_OK;
}

HRESULT D3d9Device::validate_device(D3DDDIARG_VALIDATETEXTURESTAGESTATE *args)
{
    AV_SCOPE("D3d9Device::validate_device");
    args->NumPasses = 1u;
    return S_OK;
}

HRESULT D3d9Device::get_info(UINT info, void *data, UINT bytes)
{
    AV_SCOPE("D3d9Device::get_info");
    if (info != D3DDDIDEVINFOID_VCACHE || data == nullptr || bytes < sizeof(D3DDDIDEVINFO_VCACHE)) return E_FAIL;
    return d3d::VcacheInfo().write(data, bytes) ? S_OK : E_FAIL;
}

HRESULT D3d9Device::multiply_transform(const D3DDDIARG_MULTIPLYTRANSFORM *)
{
    AV_SCOPE("D3d9Device::multiply_transform");
    return S_OK;
}

HRESULT D3d9Device::set_transform(const D3DDDIARG_SETTRANSFORM *)
{
    AV_SCOPE("D3d9Device::set_transform");
    return S_OK;
}

HRESULT D3d9Device::set_material(const D3DDDIARG_SETMATERIAL *)
{
    AV_SCOPE("D3d9Device::set_material");
    return S_OK;
}

HRESULT D3d9Device::set_light(const D3DDDIARG_SETLIGHT *, const D3DDDI_LIGHT *)
{
    AV_SCOPE("D3d9Device::set_light");
    return S_OK;
}

HRESULT D3d9Device::create_light(const D3DDDIARG_CREATELIGHT *)
{
    AV_SCOPE("D3d9Device::create_light");
    return S_OK;
}

HRESULT D3d9Device::destroy_light(const D3DDDIARG_DESTROYLIGHT *)
{
    AV_SCOPE("D3d9Device::destroy_light");
    return S_OK;
}

HRESULT D3d9Device::set_priority(const D3DDDIARG_SETPRIORITY *)
{
    AV_SCOPE("D3d9Device::set_priority");
    return S_OK;
}

HRESULT D3d9Device::update_palette(const D3DDDIARG_UPDATEPALETTE *, const PALETTEENTRY *)
{
    AV_SCOPE("D3d9Device::update_palette");
    return S_OK;
}

HRESULT D3d9Device::set_palette(const D3DDDIARG_SETPALETTE *)
{
    AV_SCOPE("D3d9Device::set_palette");
    return S_OK;
}

HRESULT D3d9Device::set_convolution_kernel_mono(const D3DDDIARG_SETCONVOLUTIONKERNELMONO *)
{
    AV_SCOPE("D3d9Device::set_convolution_kernel_mono");
    return S_OK;
}

HRESULT D3d9Device::compose_rects(const D3DDDIARG_COMPOSERECTS *)
{
    AV_SCOPE("D3d9Device::compose_rects");
    not_implemented("ComposeRects, which no cap offers, was called");
    return S_OK;
}

HRESULT D3d9Device::query_resource_residency(const D3DDDIARG_QUERYRESOURCERESIDENCY *)
{
    AV_SCOPE("D3d9Device::query_resource_residency");
    return S_OK;
}

HRESULT D3d9Device::draw_rect_patch(const D3DDDIARG_DRAWRECTPATCH *, const D3DDDIRECTPATCH_INFO *, const FLOAT *)
{
    AV_SCOPE("D3d9Device::draw_rect_patch");
    return S_OK;
}

HRESULT D3d9Device::draw_tri_patch(const D3DDDIARG_DRAWTRIPATCH *, const D3DDDITRIPATCH_INFO *, const FLOAT *)
{
    AV_SCOPE("D3d9Device::draw_tri_patch");
    return S_OK;
}

HRESULT D3d9Device::create_decode_device(D3DDDIARG_CREATEDECODEDEVICE *)
{
    AV_SCOPE("D3d9Device::create_decode_device");
    return E_NOTIMPL;
}

HRESULT D3d9Device::destroy_decode_device(HANDLE)
{
    AV_SCOPE("D3d9Device::destroy_decode_device");
    return E_NOTIMPL;
}

HRESULT D3d9Device::set_decode_render_target(const D3DDDIARG_SETDECODERENDERTARGET *)
{
    AV_SCOPE("D3d9Device::set_decode_render_target");
    return E_NOTIMPL;
}

HRESULT D3d9Device::decode_begin_frame(D3DDDIARG_DECODEBEGINFRAME *)
{
    AV_SCOPE("D3d9Device::decode_begin_frame");
    return E_NOTIMPL;
}

HRESULT D3d9Device::decode_end_frame(D3DDDIARG_DECODEENDFRAME *)
{
    AV_SCOPE("D3d9Device::decode_end_frame");
    return E_NOTIMPL;
}

HRESULT D3d9Device::decode_execute(const D3DDDIARG_DECODEEXECUTE *)
{
    AV_SCOPE("D3d9Device::decode_execute");
    return E_NOTIMPL;
}

HRESULT D3d9Device::decode_extension_execute(const D3DDDIARG_DECODEEXTENSIONEXECUTE *)
{
    AV_SCOPE("D3d9Device::decode_extension_execute");
    return E_NOTIMPL;
}

HRESULT D3d9Device::create_video_process_device(D3DDDIARG_CREATEVIDEOPROCESSDEVICE *)
{
    AV_SCOPE("D3d9Device::create_video_process_device");
    return E_NOTIMPL;
}

HRESULT D3d9Device::destroy_video_process_device(HANDLE)
{
    AV_SCOPE("D3d9Device::destroy_video_process_device");
    return E_NOTIMPL;
}

HRESULT D3d9Device::video_process_begin_frame(HANDLE)
{
    AV_SCOPE("D3d9Device::video_process_begin_frame");
    return E_NOTIMPL;
}

HRESULT D3d9Device::video_process_end_frame(D3DDDIARG_VIDEOPROCESSENDFRAME *)
{
    AV_SCOPE("D3d9Device::video_process_end_frame");
    return E_NOTIMPL;
}

HRESULT D3d9Device::set_video_process_render_target(const D3DDDIARG_SETVIDEOPROCESSRENDERTARGET *)
{
    AV_SCOPE("D3d9Device::set_video_process_render_target");
    return E_NOTIMPL;
}

HRESULT D3d9Device::video_process_blt(const D3DDDIARG_VIDEOPROCESSBLT *)
{
    AV_SCOPE("D3d9Device::video_process_blt");
    return E_NOTIMPL;
}

HRESULT D3d9Device::create_extension_device(D3DDDIARG_CREATEEXTENSIONDEVICE *)
{
    AV_SCOPE("D3d9Device::create_extension_device");
    return E_NOTIMPL;
}

HRESULT D3d9Device::destroy_extension_device(HANDLE)
{
    AV_SCOPE("D3d9Device::destroy_extension_device");
    return E_NOTIMPL;
}

HRESULT D3d9Device::extension_execute(const D3DDDIARG_EXTENSIONEXECUTE *)
{
    AV_SCOPE("D3d9Device::extension_execute");
    return E_NOTIMPL;
}

HRESULT D3d9Device::create_overlay(D3DDDIARG_CREATEOVERLAY *)
{
    AV_SCOPE("D3d9Device::create_overlay");
    return E_NOTIMPL;
}

HRESULT D3d9Device::update_overlay(const D3DDDIARG_UPDATEOVERLAY *)
{
    AV_SCOPE("D3d9Device::update_overlay");
    return E_NOTIMPL;
}

HRESULT D3d9Device::flip_overlay(const D3DDDIARG_FLIPOVERLAY *)
{
    AV_SCOPE("D3d9Device::flip_overlay");
    return E_NOTIMPL;
}

HRESULT D3d9Device::get_overlay_color_controls(D3DDDIARG_GETOVERLAYCOLORCONTROLS *)
{
    AV_SCOPE("D3d9Device::get_overlay_color_controls");
    return E_NOTIMPL;
}

HRESULT D3d9Device::set_overlay_color_controls(const D3DDDIARG_SETOVERLAYCOLORCONTROLS *)
{
    AV_SCOPE("D3d9Device::set_overlay_color_controls");
    return E_NOTIMPL;
}

HRESULT D3d9Device::destroy_overlay(const D3DDDIARG_DESTROYOVERLAY *)
{
    AV_SCOPE("D3d9Device::destroy_overlay");
    return E_NOTIMPL;
}

HRESULT D3d9Device::resolve_shared_resource(const D3DDDIARG_RESOLVESHAREDRESOURCE *)
{
    AV_SCOPE("D3d9Device::resolve_shared_resource");
    return S_OK;
}

HRESULT D3d9Device::discard(const D3DDDIARG_DISCARD *)
{
    AV_SCOPE("D3d9Device::discard");
    return S_OK;
}

HRESULT D3d9Device::offer_resources(const D3DDDIARG_OFFERRESOURCES *)
{
    AV_SCOPE("D3d9Device::offer_resources");
    return S_OK;
}

HRESULT D3d9Device::reclaim_resources(const D3DDDIARG_RECLAIMRESOURCES *)
{
    AV_SCOPE("D3d9Device::reclaim_resources");
    return S_OK;
}

HRESULT D3d9Device::check_direct_flip_support(D3DDDIARG_CHECKDIRECTFLIPSUPPORT *args)
{
    AV_SCOPE("D3d9Device::check_direct_flip_support");
    args->Supported = FALSE;
    return S_OK;
}

HRESULT D3d9Device::check_multi_plane_overlay_support(D3DDDIARG_CHECKMULTIPLANEOVERLAYSUPPORT *args)
{
    AV_SCOPE("D3d9Device::check_multi_plane_overlay_support");
    args->Supported = FALSE;
    return S_OK;
}

HRESULT D3d9Device::present_multi_plane_overlay(const D3DDDIARG_PRESENTMULTIPLANEOVERLAY *)
{
    AV_SCOPE("D3d9Device::present_multi_plane_overlay");
    return E_NOTIMPL;
}

HRESULT D3d9Device::check_present_duration_support(D3DDDIARG_CHECKPRESENTDURATIONSUPPORT *args)
{
    AV_SCOPE("D3d9Device::check_present_duration_support");
    args->ClosestSmallerDuration = 0u;
    args->ClosestLargerDuration = 0u;
    return S_OK;
}

HRESULT D3d9Device::update_subresource_up(const D3DDDIARG_UPDATESUBRESOURCEUP *args)
{
    AV_SCOPE("D3d9Device::update_subresource_up");
    D3d9Resource *const target = resource(args->hResource);
    if (target == nullptr || args->SubResourceIndex >= target->count || args->pSysMemUP == nullptr ||
        target->kind == D3d9Resource::Kind::system)
        return E_INVALIDARG;
    if (refuses_opened(*target, "a Direct3D 9 UpdateSubresourceUP of an opened surface")) return E_NOTIMPL;
    const D3d9Subresource &level = target->subresources[args->SubResourceIndex];
    const D3DDDIBOX        whole = {0u, 0u, level.width, level.height, 0u, level.depth};
    const D3DDDIBOX       &box = args->Flags.BoxValid ? args->DstBox : whole;
    const auto *const      data = static_cast<const uint8_t *>(args->pSysMemUP);
    if (target->kind == D3d9Resource::Kind::vertex_buffer || target->kind == D3d9Resource::Kind::index_buffer) {
        if (box.Right <= box.Left || box.Right > level.width) return E_INVALIDARG;
        if (level.shadow != nullptr) memcpy(level.shadow + box.Left, data, box.Right - box.Left);
        return write_buffer(target->id, box.Left, data, box.Right - box.Left, 0u);
    }
    if (!send_states()) return lost(__func__);
    return write_texture(*target, args->SubResourceIndex, box, data, args->RowPitch, args->DepthPitch, 0u);
}

VOID D3d9Device::check_counter_info(D3DDDIARG_COUNTER_INFO *info)
{
    AV_SCOPE("D3d9Device::check_counter_info");
    *info = D3DDDIARG_COUNTER_INFO{};
}

HRESULT D3d9Device::check_counter(D3DDDIQUERYTYPE, D3DDDI_COUNTER_TYPE *, UINT *, LPSTR, UINT *, LPSTR, UINT *, LPSTR,
                                  UINT *)
{
    AV_SCOPE("D3d9Device::check_counter");
    return E_INVALIDARG;
}

HRESULT D3d9Device::set_marker()
{
    AV_SCOPE("D3d9Device::set_marker");
    return S_OK;
}

HRESULT D3d9Device::set_marker_mode(D3DDDI_MARKERTYPE, UINT)
{
    AV_SCOPE("D3d9Device::set_marker_mode");
    return S_OK;
}

}
