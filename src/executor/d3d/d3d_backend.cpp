#include "executor/d3d/d3d_backend.hpp"

#include "core/support/scope_exit.hpp"
#include "proto/d3d/resource_footprint.hpp"

#include "executor/d3d/bounded_transfer.hpp"
#include "executor/d3d/cpu_features.hpp"
#include "executor/d3d/d3d11_view_ranges.hpp"

#include "executor/teardown_budget.hpp"
#include "proto/resources/mip_extent.hpp"
#include "proto/resources/subresource_layout.hpp"

#include "executor/executor_log.hpp"
#include "executor/sharing/shared_image_shape.hpp"
#include "executor/sharing/shared_payload.hpp"

#include "executor/sharing/host_shares.hpp"
#include "executor/sharing/session_shares.hpp"


#include "core/log/log_line.hpp"
#include "core/trace/function_scope.hpp"
#include "proto/submission/blob_role.hpp"
#include "executor/owned_fd.hpp"
#include "executor/source_memory.hpp"
#include "device/abi/av_executor.h"
#include "executor/d3d/dxbc_container.hpp"
#include "executor/d3d/stream_output_declaration.hpp"
#include "executor/d3d/stream_output_signature.hpp"
#include "proto/d3d/buffer_slice_support.hpp"
#include "proto/d3d/dxgi_format_layout.hpp"
#include "proto/d3d/resource_misc.hpp"
#include "proto/resources/pitched_extent.hpp"
#include "executor/import_table.hpp"
#include "core/platform/poll_budget.hpp"
#include "executor/d3d/query_result_publisher.hpp"
#include "executor/d3d/read_window.hpp"
#include "executor/shim/conversion_target.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/host_memory_types.hpp"
#include "executor/shim/packed_yuv_storage.hpp"
#include "executor/shim/paired_columns.hpp"
#include "executor/shim/widened_rgb_storage.hpp"
#include "executor/shim/widened_texture.hpp"
#include "executor/d3d/narrowed_rows.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "executor/shim/surface_identity.hpp"
#include "executor/d3d/shared_surfaces.hpp"
#include "executor/d3d/frame_stager.hpp"
#include "executor/d3d/staged_frame.hpp"
#include "proto/resources/surface_point.hpp"
#include "proto/generated/d3d/d3d_command_names.h"
#include "proto/generated/d3d/d3d_protocol_ids.h"
#include "proto/wire/wire_arena.hpp"

namespace av {

namespace {

constexpr uint32_t stage_vertex = 0u;
constexpr uint32_t stage_hull = 1u;
constexpr uint32_t stage_domain = 2u;
constexpr uint32_t stage_geometry = 3u;
constexpr uint32_t stage_pixel = 4u;
constexpr uint32_t stage_compute = 5u;

constexpr uint32_t dimension_buffer = 1u;
constexpr uint32_t dimension_texture1d = 2u;
constexpr uint32_t dimension_texture2d = 3u;
constexpr uint32_t dimension_texture3d = 4u;

constexpr uint32_t kept_misc_flags = D3D11_RESOURCE_MISC_GENERATE_MIPS | D3D11_RESOURCE_MISC_TEXTURECUBE |
                                     D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS |
                                     D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS |
                                     D3D11_RESOURCE_MISC_BUFFER_STRUCTURED | D3D11_RESOURCE_MISC_RESOURCE_CLAMP |
                                     ResourceMisc::tile_pool_bit | ResourceMisc::tiled_bit;
constexpr uint32_t known_bind_flags = D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER |
                                      D3D11_BIND_CONSTANT_BUFFER | D3D11_BIND_SHADER_RESOURCE |
                                      D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_RENDER_TARGET |
                                      D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_UNORDERED_ACCESS;
constexpr uint32_t max_dimension = 16384u;
constexpr uint32_t creation_attempts = 2u;
constexpr uint32_t mebibyte_shift = 20u;
constexpr uint32_t no_stream = 0xffffffffu;
constexpr uint32_t dxgi_b8g8r8a8_unorm = 87u;
constexpr size_t   container_slack = 64u * 1024u;
constexpr uint64_t readback_pause_nanoseconds = 20000u;

class PresentedTexture final : public FrameStager {
public:
    PresentedTexture(D3d11HostDevice &device, ID3D11Texture2D *texture, uint32_t subresource, uint32_t width,
                     uint32_t height, uint32_t format);

    StagedFrame *stage() override;

private:
    D3d11HostDevice &device_;
    ID3D11Texture2D *texture_;
    uint32_t         subresource_;
    uint32_t         width_;
    uint32_t         height_;
    uint32_t         format_;
};

PresentedTexture::PresentedTexture(D3d11HostDevice &device, ID3D11Texture2D *texture, uint32_t subresource,
                                   uint32_t width, uint32_t height, uint32_t format)
    : device_(device), texture_(texture), subresource_(subresource), width_(width), height_(height), format_(format)
{
    AV_SCOPE("PresentedTexture::PresentedTexture");
}

StagedFrame *PresentedTexture::stage()
{
    AV_SCOPE("PresentedTexture::stage");
    const ConversionTarget target(format_, dxgi_b8g8r8a8_unorm);
    const bool             converted = target.convertible() && !target.packed_bytes();
    if (texture_ == nullptr || (!converted && !DxgiFormatLayout(format_).word_texels())) return nullptr;
    return device_.stage_frame(texture_, subresource_, width_, height_, format_);
}

}

D3dObjectKind D3dBackend::shader_kind(uint32_t stage) const
{
    AV_SCOPE("D3dBackend::shader_kind");
    switch (stage) {
    case stage_vertex: return D3dObjectKind::vertex_shader;
    case stage_hull: return D3dObjectKind::hull_shader;
    case stage_domain: return D3dObjectKind::domain_shader;
    case stage_geometry: return D3dObjectKind::geometry_shader;
    case stage_pixel: return D3dObjectKind::pixel_shader;
    case stage_compute: return D3dObjectKind::compute_shader;
    default: return D3dObjectKind::none;
    }
}

D3dBackend::D3dBackend(ExecutorLog &log)
    : d3dproto::ServerDispatch(guest_), device11_(nullptr), surfaces_(nullptr), shares_(nullptr), wake_(), fence_wake_(), clock_(), admitted_(false), held_(false), heap_(),
      blocks_(heap_), remade_(blocks_, Pool::paged), states_(blocks_),
      lines_(log.d3d11()), refusal_(lines_), arena_(nullptr), objects_(blocks_), refused_creates_(blocks_), leased_(blocks_), staging_leased_(blocks_, LeaseRecord::Kind::host), guest_(),
      region_(guest_, lines_), imports_(nullptr), slices_(blocks_, lines_), d3d12_(guest_, objects_, leased_, wake_, fence_wake_, blocks_, log.d3d12()),
      d3d9_(guest_, objects_, leased_, blocks_, slices_, fence_wake_, log.d3d9()), tiles_(objects_),
      published_(blocks_, guest_), progress11_(fence_wake_), constants_(blocks_),
      row_copies_(), rows_(&row_copies_.plain()), widened_rows_(),
      missed_key_(0u), dropped_write_(0u), batches_(), queue_drain_(), submitted_(0u), drained_(false), predication_refusal_noted_(false), mark_refused_(false),
      must_signal_(false), deferred_since_(0u), batch_ended_at_(0u), show_refused_(false), refused_use_noted_(false), lost_(false),
      memory_refused_(false), constants_unwritten_noted_(false), read_room_disagreement_noted_(false)
{
    AV_SCOPE("D3dBackend::D3dBackend");
}

bool D3dBackend::initialize(SessionShares &shares, ImportTable &imports, D3d11HostDevice *device11,
                            D3d12HostDevice *device12, SharedSurfaces *surfaces, D3d9HostDevice *device9,
                            HostMemorySource *source)
{
    AV_SCOPE("D3dBackend::initialize");
    if (device11 == nullptr || !device11->admit(wake_)) return false;
    admitted_ = true;
    device11_ = device11;
    VkPhysicalDeviceMemoryProperties memory{};
    device11->vulkan().table().memory_properties(memory);
    rows_ = &row_copies_.for_staging(HostMemoryTypes(memory), CpuFeatures());
    surfaces_ = surfaces;
    shares_ = &shares;
    imports_ = &imports;
    d3d12_.initialize(imports, device12, device11, surfaces, &shares, source);
    d3d9_.initialize(device9, surfaces, device11, &shares, &imports);
    lost_ = false;
    memory_refused_ = false;
    constants_unwritten_noted_ = false;
    return true;
}

void D3dBackend::let_go_of_thread()
{
    AV_SCOPE("D3dBackend::let_go_of_thread");
}

void D3dBackend::leave_device()
{
    AV_SCOPE("D3dBackend::leave_device");
    d3d12_.leave_device();
    heap_.bind(nullptr, UINT64_MAX);
    if (admitted_ && device11_ != nullptr) device11_->dismiss(wake_);
    admitted_ = false;
}

void D3dBackend::leave_lost_device()
{
    AV_SCOPE("D3dBackend::leave_lost_device");
    lost_ = true;
    d3d12_.leave_lost_device();
    if (admitted_ && device11_ != nullptr) device11_->dismiss(wake_);
    admitted_ = false;
}

void D3dBackend::use_host_ram(ByteLedger *ledger, uint64_t limit)
{
    AV_SCOPE("D3dBackend::use_host_ram");
    heap_.bind(ledger, limit);
}

void D3dBackend::lease_from(SessionLease *lease)
{
    AV_SCOPE("D3dBackend::lease_from");
    leased_.draw_from(lease);
    staging_leased_.draw_from(lease);
}

void D3dBackend::shut_down()
{
    AV_SCOPE("D3dBackend::shut_down");
    leased_.draw_from(nullptr);
    staging_leased_.draw_from(nullptr);
    d3d12_.shut_down();
    d3d9_.shut_down();
    if (device11_ != nullptr) {
        for (ID3DDeviceContextState *state = states_.remove_any(); state != nullptr; state = states_.remove_any()) {
            device11_->forget_state(state);
            device11_->lock(nullptr);
            state->Release();
            device11_->unlock();
        }
        device11_->lock(nullptr);
        published_.unbind();
        constants_.close();
        objects_.release_all();
        refused_creates_.clear();
        if (slices_.count() != 0u && !drained_) device11_->vulkan().idle();
        slices_.destroy_all();
        progress11_.release();
        // The runtime frees what was released only once the commands recorded since the last flush have run. The
        // host's device is shared: with no flush here the memory of a session that ended stayed taken until some
        // other session happened to flush.
        device11_->context()->Flush();
        device11_->unlock();
    }
    static_cast<void>(states_.select(0u));
    if (admitted_) device11_->dismiss(wake_);
    admitted_ = false;
    wake_.clear();
    fence_wake_.unbind();
    device11_ = nullptr;
    shares_ = nullptr;
    imports_ = nullptr;
    queue_drain_.forget();
    work_window_.forget();
    submitted_ = 0u;
    drained_ = false;
}

bool D3dBackend::knows(uint32_t command_id) const
{
    AV_SCOPE("D3dBackend::knows");
    return d3dproto::knows_command(command_id) || d3d12_.knows(command_id) || d3d9_.knows(command_id);
}

bool D3dBackend::run(uint32_t command_id, WireReader &payload, WireWriter &reply, WireArena &arena)
{
    AV_SCOPE("D3dBackend::run");
    if (device11_ == nullptr) return false;
    submitted_++;
    drained_ = false;
    blocks_.forget();
    if (d3d12_.knows(command_id)) {
        must_signal_ = true;
        finish_d3d11();
        return d3d12_.run(command_id, payload, reply, arena);
    }
    if (d3d9_.knows(command_id)) {
        must_signal_ = true;
        finish_d3d11();
        return d3d9_.run(command_id, payload, reply, arena);
    }
    if (!held_) device11_->lock(states_.selected());
    else device11_->select(states_.selected());
    held_ = true;
    arena_ = &arena;
    objects_.forget_miss();
    const bool ran = d3dproto::dispatch_command(*this, command_id, payload, reply, arena);
    arena_ = nullptr;
    if (ran) return true;
    if (refused_creates_.holds(objects_.missed())) {
        if (!refused_use_noted_)
            LogLine(lines_)
                .text(d3dproto::command_name(command_id))
                .text(" names ")
                .number(objects_.missed())
                .text(", which the host refused to make: the command is dropped, as every later one naming it is")
                .write();
        refused_use_noted_ = true;
        return true;
    }
    return states_.refuse(refusal_, d3dproto::command_name(command_id),
                          blocks_.refusal(static_cast<uint32_t>(DXGI_ERROR_DRIVER_INTERNAL_ERROR)));
}

bool D3dBackend::drain(TeardownBudget &budget)
{
    AV_SCOPE("D3dBackend::drain");
    if (device11_ == nullptr) return true;
    bool drained = d3d12_.drain_within(budget);
    if (!d3d9_.drain_within(budget)) drained = false;
    if (!has_device()) return drained;
    if (!drain_queue(budget)) drained = false;
    return drained;
}

bool D3dBackend::drain_queue(TeardownBudget &budget)
{
    AV_SCOPE("D3dBackend::drain_queue");
    if (lost_ || device11_->lost()) {
        leave_lost_device();
        return false;
    }
    device11_->lock(nullptr);
    if (progress11_.deferred()) signal_batches();
    const bool marked = queue_drain_.mark(device11_->vulkan(), submitted_);
    device11_->unlock();
    const bool reached = marked && queue_drain_.reached(device11_->vulkan(), budget.remaining());
    if (reached) drained_ = true;
    return reached;
}

void D3dBackend::await_batch()
{
    AV_SCOPE("D3dBackend::await_batch");
    must_signal_ = true;
}

void D3dBackend::end_batch()
{
    AV_SCOPE("D3dBackend::end_batch");
    d3d9_.end_batch();
    d3d12_.end_batch();
    finish_d3d11();
    if (device11_ != nullptr && device11_->refused_memory()) memory_refused_ = true;
    if (device11_ != nullptr) device11_->note_skipped_for_memory();
    batches_.end(issued(), completed());
}

D3dBatchCounter::Marks D3dBackend::issued() const
{
    AV_SCOPE("D3dBackend::issued");
    uint64_t marked12 = 0u;
    uint64_t reached12 = 0u;
    d3d12_.gpu_progress(marked12, reached12);
    return D3dBatchCounter::Marks{progress11_.issued(), marked12, d3d9_.marked(), d3d9_.lent_issued()};
}

D3dBatchCounter::Marks D3dBackend::completed() const
{
    AV_SCOPE("D3dBackend::completed");
    uint64_t marked12 = 0u;
    uint64_t reached12 = 0u;
    d3d12_.gpu_progress(marked12, reached12);
    return D3dBatchCounter::Marks{progress11_.reached(), reached12, d3d9_.reached(), d3d9_.lent_reached()};
}

void D3dBackend::finish_d3d11()
{
    AV_SCOPE("D3dBackend::finish_d3d11");
    if (!held_) return;
    if (progress11_.fence() == nullptr) progress11_.adopt(device11_->make_fence(progress11_.marked()));
    const uint64_t now = clock_.now_nanoseconds();
    if (defers(now)) {
        if (!progress11_.deferred()) deferred_since_ = now;
        progress11_.defer();
    } else {
        signal_batches();
    }
    must_signal_ = false;
    batch_ended_at_ = now;
    static_cast<void>(published_.publish(device11_->context()));
    held_ = false;
    device11_->unlock();
}

bool D3dBackend::defers(uint64_t now) const
{
    AV_SCOPE("D3dBackend::defers");
    if (must_signal_ || progress11_.fence() == nullptr || published_.needs_flush()) return false;
    return !progress11_.deferred() || now - deferred_since_ < most_deferred_nanoseconds;
}

void D3dBackend::signal_batches()
{
    AV_SCOPE("D3dBackend::signal_batches");
    if (device11_->signal(progress11_.fence(), progress11_.next())) {
        progress11_.signalled();
        published_.flushed();
        slices_.reclaim();
        return;
    }
    if (!mark_refused_)
        LogLine(lines_).text("no fence marks the session's batches: they complete as recorded").write();
    mark_refused_ = true;
    if (published_.needs_flush()) {
        device11_->context()->Flush();
        published_.flushed();
    }
}

bool D3dBackend::signal_when_idle()
{
    AV_SCOPE("D3dBackend::signal_when_idle");
    if (device11_ == nullptr || held_ || !progress11_.deferred()) return false;
    if (clock_.now_nanoseconds() - batch_ended_at_ < idle_signal_nanoseconds) return true;
    device11_->lock(nullptr);
    signal_batches();
    device11_->unlock();
    return progress11_.deferred();
}

bool D3dBackend::poll()
{
    AV_SCOPE("D3dBackend::poll");
    const bool deferred = signal_when_idle();
    const bool unwatched = progress11_.polled() || d3d9_.polled();
    batches_.retire(completed());
    if (unwatched || deferred) fence_wake_.retry_later();
    else fence_wake_.settled();
    if (device11_ == nullptr || held_ || !published_.pending()) return unwatched || deferred;
    device11_->lock(nullptr);
    const bool pending = published_.publish(device11_->context());
    device11_->unlock();
    return pending || unwatched || deferred;
}

void D3dBackend::bind_signal(void (*signal)(void *context), void *context)
{
    AV_SCOPE("D3dBackend::bind_signal");
    wake_.bind(signal, context);
    fence_wake_.bind(signal, context);
}

void D3dBackend::gpu_progress(uint64_t &marked, uint64_t &reached) const
{
    AV_SCOPE("D3dBackend::gpu_progress");
    marked = batches_.marked();
    reached = lost() ? marked : batches_.reached(completed());
}

bool D3dBackend::lost() const
{
    AV_SCOPE("D3dBackend::lost");
    return lost_ || memory_refused_ || (device11_ != nullptr && device11_->lost()) || d3d12_.lost() || d3d9_.lost();
}

bool D3dBackend::lose_device()
{
    AV_SCOPE("D3dBackend::lose_device");
    return device11_ != nullptr && device11_->lose();
}

bool D3dBackend::adopt(SourceMemory &memory, const BlobRole &role, uint64_t &handle)
{
    AV_SCOPE("D3dBackend::adopt");
    if (role.is_arena()) return region_.adopt(memory, role, handle);
    handle = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&memory));
    return true;
}

void D3dBackend::abandon(const SourceMemory &memory, uint64_t)
{
    AV_SCOPE("D3dBackend::abandon");
    d3d12_.abandon(memory);
    d3d9_.abandon(memory);
    if (device11_ != nullptr && slices_.holds(memory)) retire_slices(memory);
}

void D3dBackend::unbind_arena(const SourceMemory &memory)
{
    AV_SCOPE("D3dBackend::unbind_arena");
    if (!region_.is(memory)) return;
    if (region_.base_of(memory) == 0u) published_.unbind();
    region_.abandon(memory);
}

void D3dBackend::retire_arena(const SourceMemory &memory)
{
    AV_SCOPE("D3dBackend::retire_arena");
    abandon(memory, 0u);
}

void D3dBackend::retire_slices(const SourceMemory &memory)
{
    AV_SCOPE("D3dBackend::retire_slices");
    const bool locked = !held_;
    if (locked) device11_->lock(nullptr);
    slices_.retire(memory);
    slices_.take_all_bound_to(memory, [this](const SliceBindings::Binding &bound) {
        ID3D11Resource *const found = objects_.find_resource(bound.resource_);
        if (found != nullptr) device11_->context()->DiscardResource(found);
        else d3d9_.discard_slice(bound);
    });
    if (locked) device11_->unlock();
}

bool D3dBackend::leave_slice(ID3D11Buffer *buffer, const SliceBindings::Binding &was)
{
    AV_SCOPE("D3dBackend::leave_slice");
    D3D11_BUFFER_DESC desc = {};
    buffer->GetDesc(&desc);
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(device11_->context()->Map(buffer, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped))) return false;
    const uint64_t kept = desc.ByteWidth < was.bytes_ ? desc.ByteWidth : was.bytes_;
    __builtin_memcpy(mapped.pData, was.slice_, static_cast<size_t>(kept));
    device11_->context()->Unmap(buffer, 0u);
    return true;
}

void D3dBackend::drop_slice(uint32_t id)
{
    AV_SCOPE("D3dBackend::drop_slice");
    SliceBindings::Binding was = {};
    static_cast<void>(slices_.leave(id, was));
}

bool D3dBackend::write_back_constants(uint32_t id, ID3D11Resource *resource)
{
    AV_SCOPE("D3dBackend::write_back_constants");
    const HRESULT written =
        constants_.release(device11_->context(), states_.selected_id(), id, static_cast<ID3D11Buffer *>(resource));
    if (SUCCEEDED(written)) return true;
    memory_refused_ = true;
    if (constants_unwritten_noted_) return false;
    constants_unwritten_noted_ = true;
    LogLine(lines_)
        .text("constant buffer ")
        .number(id)
        .text(" was not written back from the constant ring (")
        .hex(static_cast<uint32_t>(written), 8u)
        .text("): the use is skipped and its session is faulted with E_OUTOFMEMORY; later ones in this session are not "
              "logged")
        .write();
    return false;
}

ID3D11Texture2D *D3dBackend::shareable(const D3D11_TEXTURE2D_DESC &texture, uint32_t guest_misc)
{
    AV_SCOPE("D3dBackend::shareable");
    const ResourceMisc misc(guest_misc);
    if (!misc.shared()) return nullptr;
    D3D11_TEXTURE2D_DESC1 described = {};
    described.Width = texture.Width;
    described.Height = texture.Height;
    described.MipLevels = texture.MipLevels;
    described.ArraySize = texture.ArraySize;
    described.Format = texture.Format;
    described.SampleDesc = texture.SampleDesc;
    described.Usage = texture.Usage;
    described.BindFlags = texture.BindFlags;
    described.MiscFlags = texture.MiscFlags;
    return misc.rows() ? device11_->make_rows(described) : device11_->make_tiled(described);
}

ID3D11Texture2D *D3dBackend::lent_texture(const D3D11_TEXTURE2D_DESC &texture, uint64_t memory, uint32_t row_pitch)
{
    AV_SCOPE("D3dBackend::lent_texture");
    const SourceMemory *const backing = imports_ != nullptr ? imports_->named(memory) : nullptr;
    const uint64_t row_bytes = uint64_t{texture.Width} * DxgiFormatLayout(static_cast<uint32_t>(texture.Format)).element_bytes();
    if (backing == nullptr || texture.MipLevels != 1u || texture.ArraySize != 1u || texture.SampleDesc.Count != 1u ||
        texture.Height == 0u || row_bytes == 0u || row_pitch < row_bytes ||
        uint64_t{texture.Height - 1u} * row_pitch + row_bytes > backing->size()) {
        LogLine(lines_).text("a lent texture names no memory that holds it: handle ").hex(memory, 16u).write();
        return nullptr;
    }
    OwnedFd descriptor;
    if (!backing->share(descriptor)) return nullptr;
    D3D11_TEXTURE2D_DESC1 described = {};
    described.Width = texture.Width;
    described.Height = texture.Height;
    described.MipLevels = 1u;
    described.ArraySize = 1u;
    described.Format = texture.Format;
    described.SampleDesc = {1u, 0u};
    described.Usage = texture.Usage;
    described.BindFlags = texture.BindFlags;
    ID3D11Texture2D *const made = device11_->adopt_rows(descriptor, described, row_pitch);
    if (made == nullptr)
        LogLine(lines_)
            .text("the host would not make a lent texture of format ")
            .number(static_cast<uint32_t>(texture.Format))
            .text(" pitch ")
            .number(row_pitch)
            .write();
    return made;
}

bool D3dBackend::export_object(uint32_t kind, uint64_t wire_handle, SharedPayload &payload)
{
    AV_SCOPE("D3dBackend::export_object");
    payload.drop();
    if (device11_ == nullptr || kind != AV_SHARED_MEMORY || wire_handle == 0u || wire_handle > UINT32_MAX)
        return false;
    ID3D11Resource *const resource = objects_.find_resource(static_cast<uint32_t>(wire_handle));
    ID3D11Texture2D *texture = nullptr;
    if (resource == nullptr ||
        FAILED(resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&texture))))
        return false;
    const bool locked = !held_;
    if (locked) device11_->lock(nullptr);
    const bool exported = device11_->export_memory(texture, payload);
    if (locked) device11_->unlock();
    texture->Release();
    return exported;
}

bool D3dBackend::import_object(uint32_t, const SharedPayload &, uint64_t, const SharedImageShape &, uint64_t,
                               uint64_t &wire_handle, uint64_t &detail)
{
    AV_SCOPE("D3dBackend::import_object");
    wire_handle = 0u;
    detail = 0u;
    return false;
}

void D3dBackend::release_object(uint32_t, uint64_t, uint64_t)
{
    AV_SCOPE("D3dBackend::release_object");
}

bool D3dBackend::all_of(const uint32_t *ids, uint32_t count, D3dObjectKind kind) const
{
    AV_SCOPE("D3dBackend::all_of");
    for (uint32_t index = 0u; index < count; index++)
        if (ids[index] != 0u && objects_.find(ids[index], kind) == nullptr) return false;
    return true;
}

bool D3dBackend::ready() const
{
    AV_SCOPE("D3dBackend::ready");
    return states_.ready();
}

bool D3dBackend::has_device() const
{
    AV_SCOPE("D3dBackend::has_device");
    return states_.count() != 0u;
}

bool D3dBackend::extent_of(ID3D11Resource *resource, uint32_t subresource, uint32_t &width, uint32_t &height,
                           uint32_t &depth, uint32_t &format) const
{
    AV_SCOPE("D3dBackend::extent_of");
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    resource->GetType(&dimension);
    uint32_t mips = 1u, layers = 1u;
    width = height = depth = 1u;
    format = 0u;
    if (dimension == D3D11_RESOURCE_DIMENSION_BUFFER) {
        D3D11_BUFFER_DESC buffer = {};
        static_cast<ID3D11Buffer *>(resource)->GetDesc(&buffer);
        width = buffer.ByteWidth;
    } else if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE1D) {
        D3D11_TEXTURE1D_DESC texture = {};
        static_cast<ID3D11Texture1D *>(resource)->GetDesc(&texture);
        width = texture.Width;
        mips = texture.MipLevels;
        layers = texture.ArraySize;
        format = texture.Format;
    } else if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
        D3D11_TEXTURE2D_DESC texture = {};
        static_cast<ID3D11Texture2D *>(resource)->GetDesc(&texture);
        width = texture.Width;
        height = texture.Height;
        mips = texture.MipLevels;
        layers = texture.ArraySize;
        format = texture.Format;
    } else if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE3D) {
        D3D11_TEXTURE3D_DESC texture = {};
        static_cast<ID3D11Texture3D *>(resource)->GetDesc(&texture);
        width = texture.Width;
        height = texture.Height;
        depth = texture.Depth;
        mips = texture.MipLevels;
        format = texture.Format;
    } else {
        return false;
    }
    const SubresourceLayout subresources(mips, layers, 1u);
    if (!subresources.holds(subresource)) return false;
    const MipExtent extent(width, height, depth, subresources.mip_of(subresource));
    width = static_cast<uint32_t>(extent.width());
    height = extent.height();
    depth = extent.depth();
    format = WidenedTexture(resource).told(format);
    return true;
}

// What the runtime answers for the staging copy is the read's answer when it fails: E_OUTOFMEMORY where the host has no
// memory for it, as D3D11 reports it for the copy a Map of the guest's staging resource stands for.
// A resource made for the CPU to read is mapped as it is; any other is copied into one first.
bool D3dBackend::maps_for_reading(ID3D11Resource *resource, uint32_t dimension) const
{
    AV_SCOPE("D3dBackend::maps_for_reading");
    UINT access = 0u;
    if (dimension == D3D11_RESOURCE_DIMENSION_BUFFER) {
        D3D11_BUFFER_DESC buffer = {};
        static_cast<ID3D11Buffer *>(resource)->GetDesc(&buffer);
        access = buffer.CPUAccessFlags;
    } else if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE1D) {
        D3D11_TEXTURE1D_DESC texture = {};
        static_cast<ID3D11Texture1D *>(resource)->GetDesc(&texture);
        access = texture.CPUAccessFlags;
    } else if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
        D3D11_TEXTURE2D_DESC texture = {};
        static_cast<ID3D11Texture2D *>(resource)->GetDesc(&texture);
        access = texture.CPUAccessFlags;
    } else {
        D3D11_TEXTURE3D_DESC texture = {};
        static_cast<ID3D11Texture3D *>(resource)->GetDesc(&texture);
        access = texture.CPUAccessFlags;
    }
    return (access & D3D11_CPU_ACCESS_READ) != 0u;
}

HRESULT D3dBackend::staging_for(ID3D11Resource *resource, uint32_t, uint32_t width, uint32_t height, uint32_t depth,
                                uint32_t format, ID3D11Resource *&staging)
{
    AV_SCOPE("D3dBackend::staging_for");
    staging = nullptr;
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    resource->GetType(&dimension);
    ID3D11Device5 *const device = device11_->device();
    HRESULT result = E_FAIL;
    if (dimension == D3D11_RESOURCE_DIMENSION_BUFFER) {
        const D3D11_BUFFER_DESC buffer = {width, D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ, 0u, 0u};
        ID3D11Buffer *made = nullptr;
        result = device->CreateBuffer(&buffer, nullptr, &made);
        if (SUCCEEDED(result)) staging = made;
    } else if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE1D) {
        const D3D11_TEXTURE1D_DESC texture = {width, 1u, 1u, static_cast<DXGI_FORMAT>(format), D3D11_USAGE_STAGING,
                                              0u,    D3D11_CPU_ACCESS_READ, 0u};
        ID3D11Texture1D *made = nullptr;
        result = device->CreateTexture1D(&texture, nullptr, &made);
        if (SUCCEEDED(result)) staging = made;
    } else if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
        const D3D11_TEXTURE2D_DESC texture = {width, height, 1u, 1u, static_cast<DXGI_FORMAT>(format), {1u, 0u},
                                              D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ, 0u};
        ID3D11Texture2D *made = nullptr;
        result = device->CreateTexture2D(&texture, nullptr, &made);
        if (SUCCEEDED(result)) staging = made;
    } else {
        const D3D11_TEXTURE3D_DESC texture = {width, height, depth, 1u, static_cast<DXGI_FORMAT>(format),
                                              D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ, 0u};
        ID3D11Texture3D *made = nullptr;
        result = device->CreateTexture3D(&texture, nullptr, &made);
        if (SUCCEEDED(result)) staging = made;
    }
    return result;
}

bool D3dBackend::on_CreateDevice11(uint32_t device, uint32_t feature_level, uint32_t, uint32_t &hresult,
                                   uint32_t &level)
{
    AV_SCOPE("D3dBackend::on_CreateDevice11");
    hresult = static_cast<uint32_t>(E_FAIL);
    level = 0u;
    if (device == 0u || states_.find(device) != nullptr) return false;
    device11_->unlock();
    uint32_t made = 0u;
    ID3DDeviceContextState *const state = device11_->make_state(made);
    const Status kept = state == nullptr ? Status::invalid_state : states_.add(device, state);
    if (kept == Status::ok) static_cast<void>(states_.select(device));
    if (kept != Status::ok && state != nullptr) state->Release();
    device11_->lock(states_.selected());
    if (kept == Status::no_memory) hresult = static_cast<uint32_t>(E_OUTOFMEMORY);
    if (kept != Status::ok) return true;
    hresult = static_cast<uint32_t>(S_OK);
    level = feature_level != 0u && feature_level < made ? feature_level : made;
    return true;
}

bool D3dBackend::on_SelectDevice11(uint32_t device)
{
    AV_SCOPE("D3dBackend::on_SelectDevice11");
    ID3DDeviceContextState *const selected = states_.select(device);
    device11_->unlock();
    device11_->lock(selected);
    if (selected != nullptr) constants_.selected(device11_->context(), device);
    return true;
}

bool D3dBackend::on_DestroyDevice11(uint32_t device)
{
    AV_SCOPE("D3dBackend::on_DestroyDevice11");
    ID3DDeviceContextState *const state = states_.remove(device);
    if (state == nullptr) return false;
    constants_.forget_device(device);
    device11_->unlock();
    device11_->forget_state(state);
    device11_->lock(states_.selected());
    state->Release();
    return true;
}

bool D3dBackend::on_RotateResources11(uint32_t count, const uint32_t *resources)
{
    AV_SCOPE("D3dBackend::on_RotateResources11");
    if (!has_device() || count > max_rotation) return false;
    if (count < 2u) return true;
    IUnknown *textures[max_rotation] = {};
    for (uint32_t index = 0u; index < count; index++) {
        textures[index] = objects_.find(resources[index], D3dObjectKind::texture);
        if (textures[index] == nullptr) return false;
        if (drops_write(resources[index])) return true;
        for (uint32_t other = 0u; other < index; other++)
            if (textures[other] == textures[index]) return false;
    }
    uint64_t surfaces[max_rotation] = {};
    for (uint32_t index = 0u; index < count; index++) {
        ID3D11Resource *const rotated = objects_.find_resource(resources[index]);
        surfaces[index] = rotated != nullptr ? SurfaceIdentity(rotated).surface() : 0u;
    }
    flip_chains_.rotated(surfaces, count);
    for (uint32_t index = 0u; index < count; index++)
        static_cast<void>(objects_.exchange(resources[index], D3dObjectKind::texture, textures[(index + 1u) % count]));
    return remake_views(textures, count) == Status::ok;
}

Status D3dBackend::remake_views(IUnknown *const *textures, uint32_t count)
{
    AV_SCOPE("D3dBackend::remake_views");
    Status remade = Status::ok;
    for (uint32_t view = 0u; view < objects_.views() && remade == Status::ok; view++) {
        const uint32_t slot = objects_.view_slot(view);
        uint32_t      id = 0u;
        D3dObjectKind kind = D3dObjectKind::none;
        IUnknown *const object = objects_.at(slot, id, kind);
        IUnknown *viewed = objects_.viewed(slot);
        if (viewed == nullptr) {
            ID3D11Resource *resource = nullptr;
            static_cast<ID3D11View *>(object)->GetResource(&resource);
            viewed = resource;
            if (resource != nullptr) resource->Release();
            objects_.note_viewed(slot, viewed);
        }
        uint32_t found = count;
        for (uint32_t index = 0u; index < count; index++)
            if (viewed == textures[index]) found = index;
        if (found == count) continue;
        IUnknown *const made = remake_view(kind, object, static_cast<ID3D11Resource *>(textures[(found + 1u) % count]));
        if (made == nullptr) continue;
        remade = remade_.reserve(remade_.size() + 1u);
        if (remade != Status::ok) {
            made->Release();
            continue;
        }
        IUnknown *const old = objects_.exchange(id, kind, made);
        static_cast<void>(remade_.append(Remade{old, made}));
    }
    rebind_remade();
    return remade;
}

void D3dBackend::rebind_remade()
{
    AV_SCOPE("D3dBackend::rebind_remade");
    constexpr UINT srv_slots = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
    constexpr UINT uav_slots = D3D11_1_UAV_SLOT_COUNT;
    ID3D11DeviceContext *const context = device11_->context();
    ID3D11ShaderResourceView *srvs[srv_slots] = {};
    using GetSrv = void (STDMETHODCALLTYPE ID3D11DeviceContext::*)(UINT, UINT, ID3D11ShaderResourceView **);
    using SetSrv = void (STDMETHODCALLTYPE ID3D11DeviceContext::*)(UINT, UINT, ID3D11ShaderResourceView *const *);
    const GetSrv gets[] = {&ID3D11DeviceContext::VSGetShaderResources, &ID3D11DeviceContext::HSGetShaderResources,
                           &ID3D11DeviceContext::DSGetShaderResources, &ID3D11DeviceContext::GSGetShaderResources,
                           &ID3D11DeviceContext::PSGetShaderResources, &ID3D11DeviceContext::CSGetShaderResources};
    const SetSrv sets[] = {&ID3D11DeviceContext::VSSetShaderResources, &ID3D11DeviceContext::HSSetShaderResources,
                           &ID3D11DeviceContext::DSSetShaderResources, &ID3D11DeviceContext::GSSetShaderResources,
                           &ID3D11DeviceContext::PSSetShaderResources, &ID3D11DeviceContext::CSSetShaderResources};
    for (uint32_t stage = 0u; stage < 6u; stage++) {
        (context->*gets[stage])(0u, srv_slots, srvs);
        if (swap_remade(reinterpret_cast<IUnknown **>(srvs), srv_slots)) (context->*sets[stage])(0u, srv_slots, srvs);
        release_all(reinterpret_cast<IUnknown **>(srvs), srv_slots);
    }
    ID3D11UnorderedAccessView *uavs[uav_slots] = {};
    context->CSGetUnorderedAccessViews(0u, uav_slots, uavs);
    if (swap_remade(reinterpret_cast<IUnknown **>(uavs), uav_slots)) context->CSSetUnorderedAccessViews(0u, uav_slots, uavs, nullptr);
    release_all(reinterpret_cast<IUnknown **>(uavs), uav_slots);
    ID3D11RenderTargetView *rtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView *dsv = nullptr;
    context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvs, &dsv);
    const bool targets = swap_remade(reinterpret_cast<IUnknown **>(rtvs), D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT);
    const bool depth = swap_remade(reinterpret_cast<IUnknown **>(&dsv), 1u);
    if (targets || depth) context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvs, dsv);
    release_all(reinterpret_cast<IUnknown **>(rtvs), D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT);
    release_all(reinterpret_cast<IUnknown **>(&dsv), 1u);
    for (const Remade &one : remade_) one.old_->Release();
    remade_.truncate(0u);
}

bool D3dBackend::swap_remade(IUnknown **bound, uint32_t count) const
{
    AV_SCOPE("D3dBackend::swap_remade");
    bool swapped = false;
    for (uint32_t slot = 0u; slot < count; slot++) {
        if (bound[slot] == nullptr) continue;
        for (const Remade &one : remade_) {
            if (bound[slot] != one.old_) continue;
            bound[slot]->Release();
            bound[slot] = one.made_;
            bound[slot]->AddRef();
            swapped = true;
            break;
        }
    }
    return swapped;
}

void D3dBackend::release_all(IUnknown **held, uint32_t count) const
{
    AV_SCOPE("D3dBackend::release_all");
    for (uint32_t slot = 0u; slot < count; slot++)
        if (held[slot] != nullptr) held[slot]->Release();
}

IUnknown *D3dBackend::remake_view(D3dObjectKind kind, IUnknown *view, ID3D11Resource *texture)
{
    AV_SCOPE("D3dBackend::remake_view");
    ID3D11Device5 *const device = device11_->device();
    if (kind == D3dObjectKind::shader_resource_view) {
        D3D11_SHADER_RESOURCE_VIEW_DESC desc = {};
        static_cast<ID3D11ShaderResourceView *>(view)->GetDesc(&desc);
        ID3D11ShaderResourceView *made = nullptr;
        return SUCCEEDED(device->CreateShaderResourceView(texture, &desc, &made)) ? made : nullptr;
    }
    if (kind == D3dObjectKind::render_target_view) {
        D3D11_RENDER_TARGET_VIEW_DESC desc = {};
        static_cast<ID3D11RenderTargetView *>(view)->GetDesc(&desc);
        ID3D11RenderTargetView *made = nullptr;
        return SUCCEEDED(device->CreateRenderTargetView(texture, &desc, &made)) ? made : nullptr;
    }
    if (kind == D3dObjectKind::depth_stencil_view) {
        D3D11_DEPTH_STENCIL_VIEW_DESC desc = {};
        static_cast<ID3D11DepthStencilView *>(view)->GetDesc(&desc);
        ID3D11DepthStencilView *made = nullptr;
        return SUCCEEDED(device->CreateDepthStencilView(texture, &desc, &made)) ? made : nullptr;
    }
    D3D11_UNORDERED_ACCESS_VIEW_DESC desc = {};
    static_cast<ID3D11UnorderedAccessView *>(view)->GetDesc(&desc);
    ID3D11UnorderedAccessView *made = nullptr;
    return SUCCEEDED(device->CreateUnorderedAccessView(texture, &desc, &made)) ? made : nullptr;
}

bool D3dBackend::on_QueryCaps11(d3dproto::Caps11 &caps, uint8_t *formats, uint64_t formats_capacity,
                                uint64_t &formats_size)
{
    AV_SCOPE("D3dBackend::on_QueryCaps11");
    caps = device11_->capabilities().caps();
    formats_size = device11_->capabilities().formats().give(formats, formats_capacity);
    return true;
}

bool D3dBackend::on_ClearState11()
{
    AV_SCOPE("D3dBackend::on_ClearState11");
    if (!has_device()) return false;
    device11_->context()->ClearState();
    constants_.cleared(states_.selected_id());
    return true;
}

bool D3dBackend::on_Flush11()
{
    AV_SCOPE("D3dBackend::on_Flush11");
    if (!has_device()) return false;
    device11_->context()->Flush();
    published_.flushed();
    must_signal_ = true;
    return true;
}

bool D3dBackend::on_Finish11(uint32_t &hresult)
{
    AV_SCOPE("D3dBackend::on_Finish11");
    if (!has_device()) return false;
    device11_->context()->Flush();
    must_signal_ = true;
    const HRESULT removed = device11_->device()->GetDeviceRemovedReason();
    lost_ = lost_ || FAILED(removed);
    const uint32_t own = states_.removed_reason(states_.selected_id());
    hresult = own != 0u ? own : memory_refused_ ? static_cast<uint32_t>(E_OUTOFMEMORY) : static_cast<uint32_t>(removed);
    return true;
}

bool D3dBackend::on_DestroyObject(uint32_t id)
{
    AV_SCOPE("D3dBackend::on_DestroyObject");
    leased_.release(id);
    staging_leased_.release(id);
    if (refused_creates_.forget(id)) return true;
    D3dObjectKind kind = D3dObjectKind::none;
    IUnknown *const found = objects_.find_any(id, kind);
    if (found == nullptr || kind >= D3dObjectKind::heap12) return false;
    published_.forget(id);
    constants_.forget(id);
    drop_slice(id);
    objects_.remove(id);
    return true;
}

bool D3dBackend::on_CreateResource(uint32_t id, const d3dproto::ResourceDesc &desc, uint64_t shared_key,
                                   uint64_t memory, uint32_t row_pitch)
{
    AV_SCOPE("D3dBackend::on_CreateResource");
    if (!has_device() || !DxgiFormatLayout(desc.format).known() || (desc.bind_flags & ~known_bind_flags) != 0u) return false;
    if (desc.width == 0u || desc.mip_levels > 16u) return false;
    const ResourceFootprint footprint(desc);
    (footprint.leased_as() == LeaseRecord::Kind::host ? staging_leased_ : leased_).charge(footprint.leased(memory));
    const ScopeExit settled([this] {
        leased_.settle();
        staging_leased_.settle();
    });
    const uint32_t misc = desc.misc_flags & kept_misc_flags;
    // A resource the application only maps and copies is system memory to it and is leased as such. Made a default
    // resource here it was video memory to the runtime all the same, and an application that had filled its video
    // memory was refused the staging buffer it reads that memory through, after its creation had been answered.
    const bool staged = footprint.leased_as() == LeaseRecord::Kind::host && desc.bind_flags == 0u && memory == 0u &&
                        desc.sample_count <= 1u && (misc & ~static_cast<uint32_t>(D3D11_RESOURCE_MISC_TEXTURECUBE)) == 0u;
    const D3D11_USAGE usage = staged ? D3D11_USAGE_STAGING : D3D11_USAGE_DEFAULT;
    const UINT        cpu = staged ? static_cast<UINT>(D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE) : 0u;
    ID3D11Device5 *const device = device11_->device();
    // A texture another device opens is opened as the format it was made with, so it is stored as that.
    const bool     own = desc.dimension != dimension_buffer && memory == 0u && !ResourceMisc(desc.misc_flags).shared();
    const uint32_t stored_format = own ? device11_->capabilities().widened_rgb().stored(desc.format) : desc.format;
    IUnknown *made = nullptr;
    HRESULT result = E_INVALIDARG;
    // What the host has no memory for it may have once the memory of what the guest destroyed before is taken back.
    for (uint32_t attempt = 0u; attempt < creation_attempts; attempt++) {
        if (desc.dimension == dimension_buffer) {
            if (desc.width > (uint64_t{device11_->capabilities().caps().max_buffer_mebibytes} << mebibyte_shift)) return false;
            constexpr uint32_t ddi_usage_dynamic = 2u;
            constexpr uint32_t not_dynamic = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_STREAM_OUTPUT;
            const bool dynamic = desc.usage == ddi_usage_dynamic && (desc.bind_flags & not_dynamic) == 0u &&
                                 (misc & D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS) == 0u;
            const D3D11_BUFFER_DESC buffer = {desc.width, dynamic ? D3D11_USAGE_DYNAMIC : usage,
                                              desc.bind_flags, dynamic ? static_cast<UINT>(D3D11_CPU_ACCESS_WRITE) : cpu,
                                              misc, desc.structure_stride};
            ID3D11Buffer *out = nullptr;
            result = device->CreateBuffer(&buffer, nullptr, &out);
            made = out;
        } else if (desc.dimension == dimension_texture1d) {
            if (desc.width > max_dimension || desc.depth_or_array > 2048u) return false;
            const D3D11_TEXTURE1D_DESC texture = {desc.width, desc.mip_levels, desc.depth_or_array,
                                                  static_cast<DXGI_FORMAT>(stored_format), usage,
                                                  desc.bind_flags, cpu, misc};
            ID3D11Texture1D *out = nullptr;
            result = device->CreateTexture1D(&texture, nullptr, &out);
            made = out;
        } else if (desc.dimension == dimension_texture2d) {
            if (desc.width > max_dimension || desc.height > max_dimension || desc.depth_or_array > 2048u) return false;
            D3D11_TEXTURE2D_DESC texture = {desc.width,
                                                  desc.height,
                                                  desc.mip_levels,
                                                  desc.depth_or_array,
                                                  static_cast<DXGI_FORMAT>(stored_format),
                                                  {desc.sample_count == 0u ? 1u : desc.sample_count, desc.sample_quality},
                                                  usage,
                                                  desc.bind_flags,
                                                  cpu,
                                                  misc};
            const bool paired = texture.Format == DXGI_FORMAT_YUY2 && PackedYuvStorage(*device).store(texture);
            ID3D11Texture2D *out = memory != 0u ? lent_texture(texture, memory, row_pitch) : shareable(texture, desc.misc_flags);
            if (memory != 0u) result = out != nullptr ? S_OK : E_FAIL;
            else result = out != nullptr ? S_OK : device->CreateTexture2D(&texture, nullptr, &out);
            if (paired && out != nullptr && !PairedColumns(out).pair()) {
                out->Release();
                out = nullptr;
                result = E_FAIL;
            }
            made = out;
        } else if (desc.dimension == dimension_texture3d) {
            if (desc.width > 2048u || desc.height > 2048u || desc.depth_or_array > 2048u) return false;
            const D3D11_TEXTURE3D_DESC texture = {desc.width,         desc.height, desc.depth_or_array,
                                                  desc.mip_levels,    static_cast<DXGI_FORMAT>(stored_format),
                                                  usage, desc.bind_flags, cpu, misc};
            ID3D11Texture3D *out = nullptr;
            result = device->CreateTexture3D(&texture, nullptr, &out);
            made = out;
        } else {
            return false;
        }
        if (result != E_OUTOFMEMORY || attempt + 1u == creation_attempts || !device11_->reclaim_released()) break;
    }
    if (FAILED(result) || made == nullptr) {
        if (refused_creates_.note(id, static_cast<uint32_t>(result)))
            LogLine(lines_)
                .text("the host made no resource ")
                .number(id)
                .text(" (")
                .hex(static_cast<uint32_t>(result), 8u)
                .text("): dimension ")
                .number(desc.dimension)
                .text(" format ")
                .number(desc.format)
                .text(" ")
                .number(desc.width)
                .text("x")
                .number(desc.height)
                .text("x")
                .number(desc.depth_or_array)
                .text(" mips ")
                .number(desc.mip_levels)
                .text(" bind ")
                .hex(desc.bind_flags, 8u)
                .write();
        return true;
    }
    const D3dObjectKind kind = desc.dimension == dimension_buffer ? D3dObjectKind::buffer : D3dObjectKind::texture;
    if (stored_format != desc.format && !WidenedTexture(static_cast<ID3D11Resource *>(made)).widen()) {
        made->Release();
        return false;
    }
    if (objects_.keep(id, kind, made) != Status::ok) return false;
    leased_.assign(id);
    staging_leased_.assign(id);
    ID3D11DeviceChild *child = nullptr;
    if (shared_key != 0u &&
        SUCCEEDED(made->QueryInterface(__uuidof(ID3D11DeviceChild), reinterpret_cast<void **>(&child)))) {
        static_cast<void>(SurfaceIdentity(shared_key).mark(child));
        child->Release();
    }
    const Status published =
        shared_key != 0u ? shares_->publish_resource(shared_key, made, ShareOrigin::d3d11) : Status::ok;
    if (published != Status::ok)
        LogLine(lines_)
            .text("shared key ")
            .hex(shared_key, 16u)
            .text(" not shared, status ")
            .number(static_cast<uint32_t>(published))
            .write();
    if (published == Status::ok) describe_shared_image(shared_key, made);
    if (published == Status::ok && ResourceMisc(desc.misc_flags).presented() &&
        desc.dimension == dimension_texture2d) {
        ID3D11Texture2D *texture = nullptr;
        if (SUCCEEDED(made->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&texture)))) {
            static_cast<void>(device11_->prepare_shown(shares_->domain(), shared_key, texture));
            texture->Release();
        }
    }
    return true;
}

void D3dBackend::describe_shared_image(uint64_t shared_key, IUnknown *made)
{
    AV_SCOPE("D3dBackend::describe_shared_image");
    ID3D11Texture2D *texture = nullptr;
    if (FAILED(made->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&texture)))) return;
    SharedImageShape shape;
    if (device11_->exportable_shape(texture, shape)) static_cast<void>(shares_->describe_image(shared_key, shape));
    texture->Release();
}

bool D3dBackend::on_OpenResource(uint32_t id, uint64_t shared_key, uint32_t read_only, uint32_t &found,
                                 d3dproto::ResourceDesc &desc)
{
    AV_SCOPE("D3dBackend::on_OpenResource");
    found = 0u;
    desc = d3dproto::ResourceDesc{};
    if (!has_device()) return false;
    IUnknown *const shared = device11_->open_shared(shares_->domain(), shared_key);
    if (shared == nullptr) {
        if (shared_key != missed_key_)
            LogLine(lines_)
                .text("no resource shared under key ")
                .hex(shared_key, 16u)
                .text("; ")
                .number(shares_->bound() ? shares_->shares()->live() : 0u)
                .text(" shared")
                .write();
        missed_key_ = shared_key;
        return true;
    }
    ID3D11Resource *resource = nullptr;
    const HRESULT cast = shared->QueryInterface(__uuidof(ID3D11Resource), reinterpret_cast<void **>(&resource));
    shared->Release();
    if (FAILED(cast)) return true;
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    resource->GetType(&dimension);
    desc.dimension = static_cast<uint32_t>(dimension);
    if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
        D3D11_TEXTURE2D_DESC texture = {};
        static_cast<ID3D11Texture2D *>(resource)->GetDesc(&texture);
        desc.width = texture.Width;
        desc.height = texture.Height;
        desc.depth_or_array = texture.ArraySize;
        desc.mip_levels = texture.MipLevels;
        desc.format = static_cast<uint32_t>(texture.Format);
        desc.sample_count = texture.SampleDesc.Count;
        desc.sample_quality = texture.SampleDesc.Quality;
        desc.bind_flags = texture.BindFlags;
        desc.misc_flags = texture.MiscFlags;
    } else if (dimension == D3D11_RESOURCE_DIMENSION_BUFFER) {
        D3D11_BUFFER_DESC buffer = {};
        static_cast<ID3D11Buffer *>(resource)->GetDesc(&buffer);
        desc.width = buffer.ByteWidth;
        desc.bind_flags = buffer.BindFlags;
        desc.misc_flags = buffer.MiscFlags;
        desc.structure_stride = buffer.StructureByteStride;
    }
    const D3dObjectKind kind =
        dimension == D3D11_RESOURCE_DIMENSION_BUFFER ? D3dObjectKind::buffer : D3dObjectKind::texture;
    if (objects_.keep(id, kind, resource) != Status::ok) return false;
    if (read_only != 0u) objects_.limit(id);
    found = 1u;
    return true;
}

bool D3dBackend::drops_write(uint32_t id)
{
    AV_SCOPE("D3dBackend::drops_write");
    if (!objects_.limited(id)) return false;
    if (id != dropped_write_)
        LogLine(lines_).text("a write to ").number(id).text(", which its session opened read-only, is dropped").write();
    dropped_write_ = id;
    return true;
}

bool D3dBackend::refused_view(uint32_t id, HRESULT result)
{
    AV_SCOPE("D3dBackend::refused_view");
    if (refused_creates_.note(id, static_cast<uint32_t>(result)))
        LogLine(lines_)
            .text("the host made no view ")
            .number(id)
            .text(" (")
            .hex(static_cast<uint32_t>(result), 8u)
            .text(")")
            .write();
    return true;
}

bool D3dBackend::on_CreateShaderResourceView(uint32_t id, const d3dproto::ViewDesc &desc)
{
    AV_SCOPE("D3dBackend::on_CreateShaderResourceView");
    ID3D11Resource *const resource = objects_.find_resource(desc.resource);
    if (resource == nullptr && refused_creates_.holds(desc.resource))
        return refused_view(id, static_cast<HRESULT>(refused_creates_.hresult_of(desc.resource)));
    if (resource == nullptr || !DxgiFormatLayout(desc.format).known() ||
        !D3d11ViewRanges(*resource).admits_shader_resource(desc))
        return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC view = {};
    view.Format = static_cast<DXGI_FORMAT>(WidenedTexture(resource).stored(desc.format));
    view.ViewDimension = static_cast<D3D11_SRV_DIMENSION>(desc.dimension);
    static_assert(sizeof(view.Buffer) <= sizeof(desc.args));
    __builtin_memcpy(&view.Buffer, desc.args, sizeof(uint32_t) * 4u);
    if (view.ViewDimension == D3D11_SRV_DIMENSION_BUFFEREX) view.BufferEx.Flags = desc.flags;
    ID3D11ShaderResourceView *made = nullptr;
    const HRESULT viewed = device11_->device()->CreateShaderResourceView(resource, &view, &made);
    if (FAILED(viewed)) return refused_view(id, viewed);
    if (objects_.keep(id, D3dObjectKind::shader_resource_view, made) != Status::ok) return false;
    // GenerateMips writes through a view that otherwise only reads.
    if (objects_.limited(desc.resource)) objects_.limit(id);
    return true;
}

bool D3dBackend::on_CreateRenderTargetView(uint32_t id, const d3dproto::ViewDesc &desc)
{
    AV_SCOPE("D3dBackend::on_CreateRenderTargetView");
    ID3D11Resource *const resource = objects_.find_resource(desc.resource);
    if (resource == nullptr && refused_creates_.holds(desc.resource))
        return refused_view(id, static_cast<HRESULT>(refused_creates_.hresult_of(desc.resource)));
    if (resource == nullptr || !DxgiFormatLayout(desc.format).known() ||
        !D3d11ViewRanges(*resource).admits_render_target(desc))
        return false;
    if (objects_.limited(desc.resource)) return refused_view(id, static_cast<HRESULT>(access_denied));
    D3D11_RENDER_TARGET_VIEW_DESC view = {};
    view.Format = static_cast<DXGI_FORMAT>(WidenedTexture(resource).stored(desc.format));
    view.ViewDimension = static_cast<D3D11_RTV_DIMENSION>(desc.dimension);
    __builtin_memcpy(&view.Buffer, desc.args, sizeof(uint32_t) * 3u);
    ID3D11RenderTargetView *made = nullptr;
    const HRESULT viewed = device11_->device()->CreateRenderTargetView(resource, &view, &made);
    if (FAILED(viewed)) return refused_view(id, viewed);
    return objects_.keep(id, D3dObjectKind::render_target_view, made) == Status::ok;
}

bool D3dBackend::on_CreateDepthStencilView(uint32_t id, const d3dproto::ViewDesc &desc)
{
    AV_SCOPE("D3dBackend::on_CreateDepthStencilView");
    ID3D11Resource *const resource = objects_.find_resource(desc.resource);
    if (resource == nullptr && refused_creates_.holds(desc.resource))
        return refused_view(id, static_cast<HRESULT>(refused_creates_.hresult_of(desc.resource)));
    if (resource == nullptr || !DxgiFormatLayout(desc.format).known() ||
        !D3d11ViewRanges(*resource).admits_depth_stencil(desc))
        return false;
    constexpr uint32_t reads_only = D3D11_DSV_READ_ONLY_DEPTH | D3D11_DSV_READ_ONLY_STENCIL;
    if (objects_.limited(desc.resource) && (desc.flags & reads_only) != reads_only)
        return refused_view(id, static_cast<HRESULT>(access_denied));
    D3D11_DEPTH_STENCIL_VIEW_DESC view = {};
    view.Format = static_cast<DXGI_FORMAT>(desc.format);
    view.ViewDimension = static_cast<D3D11_DSV_DIMENSION>(desc.dimension);
    view.Flags = desc.flags & (D3D11_DSV_READ_ONLY_DEPTH | D3D11_DSV_READ_ONLY_STENCIL);
    __builtin_memcpy(&view.Texture1D, desc.args, sizeof(uint32_t) * 3u);
    ID3D11DepthStencilView *made = nullptr;
    const HRESULT viewed = device11_->device()->CreateDepthStencilView(resource, &view, &made);
    if (FAILED(viewed)) return refused_view(id, viewed);
    return objects_.keep(id, D3dObjectKind::depth_stencil_view, made) == Status::ok;
}

bool D3dBackend::on_CreateUnorderedAccessView(uint32_t id, const d3dproto::ViewDesc &desc)
{
    AV_SCOPE("D3dBackend::on_CreateUnorderedAccessView");
    ID3D11Resource *const resource = objects_.find_resource(desc.resource);
    if (resource == nullptr && refused_creates_.holds(desc.resource))
        return refused_view(id, static_cast<HRESULT>(refused_creates_.hresult_of(desc.resource)));
    if (resource == nullptr || !DxgiFormatLayout(desc.format).known() ||
        !D3d11ViewRanges(*resource).admits_unordered_access(desc))
        return false;
    if (objects_.limited(desc.resource)) return refused_view(id, static_cast<HRESULT>(access_denied));
    D3D11_UNORDERED_ACCESS_VIEW_DESC view = {};
    view.Format = static_cast<DXGI_FORMAT>(WidenedTexture(resource).stored(desc.format));
    view.ViewDimension = static_cast<D3D11_UAV_DIMENSION>(desc.dimension);
    __builtin_memcpy(&view.Buffer, desc.args, sizeof(uint32_t) * 3u);
    if (view.ViewDimension == D3D11_UAV_DIMENSION_BUFFER) view.Buffer.Flags = desc.flags;
    ID3D11UnorderedAccessView *made = nullptr;
    const HRESULT viewed = device11_->device()->CreateUnorderedAccessView(resource, &view, &made);
    if (FAILED(viewed)) return refused_view(id, viewed);
    return objects_.keep(id, D3dObjectKind::unordered_access_view, made) == Status::ok;
}

bool D3dBackend::refused_shader(const char *why) const
{
    AV_SCOPE("D3dBackend::refused_shader");
    LogLine(lines_).text("CreateShader ").text(why).write();
    return false;
}

bool D3dBackend::on_CreateShader(uint32_t id, uint32_t stage, uint32_t input_count,
                                 const d3dproto::SignatureEntry *inputs, uint32_t output_count,
                                 const d3dproto::SignatureEntry *outputs, uint32_t patch_count,
                                 const d3dproto::SignatureEntry *patch_constants, uint32_t stream_out_count,
                                 const d3dproto::StreamOutEntry *stream_out, uint32_t stride_count,
                                 const uint32_t *strides, uint32_t rasterized_stream, const uint8_t *code,
                                 uint64_t code_size)
{
    AV_SCOPE("D3dBackend::on_CreateShader");
    const D3dObjectKind kind = shader_kind(stage);
    if (!has_device() || kind == D3dObjectKind::none || code == nullptr) return refused_shader("names no device, stage or code");
    const size_t capacity = static_cast<size_t>(code_size) + container_slack;
    uint8_t *const storage = arena_ == nullptr ? nullptr : arena_->allocate<uint8_t>(capacity);
    if (storage == nullptr) return refused_shader("has no arena room");
    DxbcContainer container(storage, capacity);
    const bool pixel = stage == stage_pixel;
    const bool streams = stage == stage_geometry && stream_out_count != 0u;
    const StreamOutputSignature completed(outputs, output_count, stream_out, streams ? stream_out_count : 0u);
    const d3dproto::SignatureEntry *const all_outputs = completed.entries();
    const uint32_t                        all_count = completed.count();
    if (!container.add_signature(DxbcContainer::Role::input, inputs, input_count, false) ||
        !container.add_signature(DxbcContainer::Role::output, all_outputs, all_count, pixel) ||
        (patch_count != 0u &&
         !container.add_signature(DxbcContainer::Role::patch_constant, patch_constants, patch_count, false)) ||
        !container.add_code(code, static_cast<size_t>(code_size)))
        return refused_shader("has a signature or code the container refuses");
    const size_t size = container.finish();
    if (size == 0u) return refused_shader("made an empty container");
    ID3D11Device5 *const device = device11_->device();
    HRESULT result = E_INVALIDARG;
    IUnknown *made = nullptr;
    switch (stage) {
    case stage_vertex: {
        ID3D11VertexShader *out = nullptr;
        result = device->CreateVertexShader(storage, size, nullptr, &out);
        made = out;
        break;
    }
    case stage_hull: {
        ID3D11HullShader *out = nullptr;
        result = device->CreateHullShader(storage, size, nullptr, &out);
        made = out;
        break;
    }
    case stage_domain: {
        ID3D11DomainShader *out = nullptr;
        result = device->CreateDomainShader(storage, size, nullptr, &out);
        made = out;
        break;
    }
    case stage_geometry: {
        ID3D11GeometryShader *out = nullptr;
        if (stream_out_count == 0u) {
            result = device->CreateGeometryShader(storage, size, nullptr, &out);
        } else {
            const StreamOutputDeclaration<d3dproto::StreamOutEntry> declaration(stream_out, stream_out_count, strides,
                                                                                stride_count, rasterized_stream);
            if (!declaration.holds()) return refused_shader("has a stream output declaration that is not valid");
            D3D11_SO_DECLARATION_ENTRY entries[128] = {};
            for (uint32_t index = 0u; index < stream_out_count; index++) {
                const d3dproto::StreamOutEntry &entry = stream_out[index];
                entries[index].Stream = entry.stream;
                entries[index].OutputSlot = static_cast<BYTE>(entry.output_slot);
                entries[index].StartComponent = static_cast<BYTE>(declaration.start_component(index));
                entries[index].ComponentCount = static_cast<BYTE>(declaration.component_count(index));
                if (entry.register_index == no_stream) continue;
                d3dproto::SignatureEntry named = {};
                bool                     found = false;
                for (uint32_t output = 0u; output < all_count; output++)
                    if (all_outputs[output].register_index == entry.register_index &&
                        all_outputs[output].stream == entry.stream) {
                        named = all_outputs[output];
                        found = true;
                    }
                if (!found) return refused_shader("streams a register its outputs do not name");
                uint32_t semantic = 0u;
                entries[index].SemanticName = container.semantic_of(named, false, semantic);
                entries[index].SemanticIndex = semantic;
            }
            result = device->CreateGeometryShaderWithStreamOutput(
                storage, size, entries, stream_out_count, strides, stride_count,
                rasterized_stream == no_stream ? D3D11_SO_NO_RASTERIZED_STREAM : rasterized_stream, nullptr, &out);
        }
        made = out;
        break;
    }
    case stage_pixel: {
        ID3D11PixelShader *out = nullptr;
        result = device->CreatePixelShader(storage, size, nullptr, &out);
        made = out;
        break;
    }
    default: {
        ID3D11ComputeShader *out = nullptr;
        result = device->CreateComputeShader(storage, size, nullptr, &out);
        made = out;
        break;
    }
    }
    if (FAILED(result) || made == nullptr) {
        LogLine(lines_).text("the host made no shader of stage ").number(stage).text(" (").hex(static_cast<uint32_t>(result), 8u).text(")").write();
        return true;
    }
    return objects_.keep(id, kind, made) == Status::ok;
}

bool D3dBackend::on_CreateInputLayout(uint32_t id, uint32_t element_count, const d3dproto::InputElement *elements)
{
    AV_SCOPE("D3dBackend::on_CreateInputLayout");
    if (!has_device()) return false;
    D3D11_INPUT_ELEMENT_DESC descs[32] = {};
    uint32_t registers[32] = {};
    uint32_t distinct = 0u;
    for (uint32_t index = 0u; index < element_count; index++) {
        const d3dproto::InputElement &element = elements[index];
        if (!DxgiFormatLayout(element.format).known() || element.input_slot >= 32u || element.input_register >= 32u)
            return false;
        descs[index].SemanticName = "AV";
        descs[index].SemanticIndex = element.input_register * 4u;
        descs[index].Format = static_cast<DXGI_FORMAT>(element.format);
        descs[index].InputSlot = element.input_slot;
        descs[index].AlignedByteOffset = element.aligned_byte_offset;
        descs[index].InputSlotClass = static_cast<D3D11_INPUT_CLASSIFICATION>(element.classification);
        descs[index].InstanceDataStepRate = element.step_rate;
        bool seen = false;
        for (uint32_t earlier = 0u; earlier < distinct; earlier++) seen = seen || registers[earlier] == element.input_register;
        if (!seen) registers[distinct++] = element.input_register;
    }
    uint8_t storage[4096];
    DxbcContainer container(storage, sizeof(storage));
    if (!container.add_layout_signature(registers, distinct)) return false;
    const size_t size = container.finish();
    if (size == 0u) return false;
    ID3D11InputLayout *made = nullptr;
    if (FAILED(device11_->device()->CreateInputLayout(descs, element_count, storage, size, &made))) return true;
    return objects_.keep(id, D3dObjectKind::input_layout, made) == Status::ok;
}

bool D3dBackend::on_CreateBlendState(uint32_t id, const d3dproto::BlendDesc &desc)
{
    AV_SCOPE("D3dBackend::on_CreateBlendState");
    if (!has_device()) return false;
    D3D11_BLEND_DESC1 blend = {};
    blend.AlphaToCoverageEnable = desc.alpha_to_coverage != 0u;
    blend.IndependentBlendEnable = desc.independent_blend != 0u;
    for (uint32_t target = 0u; target < 8u; target++) {
        const d3dproto::RenderTargetBlend &in = desc.targets[target];
        D3D11_RENDER_TARGET_BLEND_DESC1 &out = blend.RenderTarget[target];
        out.BlendEnable = in.blend_enable != 0u;
        out.LogicOpEnable = in.logic_op_enable != 0u;
        out.SrcBlend = static_cast<D3D11_BLEND>(in.src_blend);
        out.DestBlend = static_cast<D3D11_BLEND>(in.dest_blend);
        out.BlendOp = static_cast<D3D11_BLEND_OP>(in.blend_op);
        out.SrcBlendAlpha = static_cast<D3D11_BLEND>(in.src_blend_alpha);
        out.DestBlendAlpha = static_cast<D3D11_BLEND>(in.dest_blend_alpha);
        out.BlendOpAlpha = static_cast<D3D11_BLEND_OP>(in.blend_op_alpha);
        out.LogicOp = static_cast<D3D11_LOGIC_OP>(in.logic_op);
        out.RenderTargetWriteMask = static_cast<UINT8>(in.write_mask);
    }
    ID3D11BlendState1 *made = nullptr;
    if (FAILED(device11_->device()->CreateBlendState1(&blend, &made))) return true;
    return objects_.keep(id, D3dObjectKind::blend_state, made) == Status::ok;
}

bool D3dBackend::on_CreateDepthStencilState(uint32_t id, const d3dproto::DepthStencilDesc &desc)
{
    AV_SCOPE("D3dBackend::on_CreateDepthStencilState");
    if (!has_device()) return false;
    D3D11_DEPTH_STENCIL_DESC state = {};
    state.DepthEnable = desc.depth_enable != 0u;
    state.DepthWriteMask = static_cast<D3D11_DEPTH_WRITE_MASK>(desc.depth_write_mask);
    state.DepthFunc = static_cast<D3D11_COMPARISON_FUNC>(desc.depth_func);
    state.StencilEnable = desc.stencil_enable != 0u;
    state.StencilReadMask = static_cast<UINT8>(desc.stencil_read_mask);
    state.StencilWriteMask = static_cast<UINT8>(desc.stencil_write_mask);
    const d3dproto::StencilOp *const faces[2] = {&desc.front, &desc.back};
    D3D11_DEPTH_STENCILOP_DESC *const outs[2] = {&state.FrontFace, &state.BackFace};
    for (uint32_t face = 0u; face < 2u; face++) {
        outs[face]->StencilFailOp = static_cast<D3D11_STENCIL_OP>(faces[face]->fail);
        outs[face]->StencilDepthFailOp = static_cast<D3D11_STENCIL_OP>(faces[face]->depth_fail);
        outs[face]->StencilPassOp = static_cast<D3D11_STENCIL_OP>(faces[face]->pass);
        outs[face]->StencilFunc = static_cast<D3D11_COMPARISON_FUNC>(faces[face]->func);
    }
    ID3D11DepthStencilState *made = nullptr;
    if (FAILED(device11_->device()->CreateDepthStencilState(&state, &made))) return true;
    return objects_.keep(id, D3dObjectKind::depth_stencil_state, made) == Status::ok;
}

bool D3dBackend::on_CreateRasterizerState(uint32_t id, const d3dproto::RasterizerDesc &desc)
{
    AV_SCOPE("D3dBackend::on_CreateRasterizerState");
    if (!has_device()) return false;
    D3D11_RASTERIZER_DESC2 state = {};
    state.FillMode = static_cast<D3D11_FILL_MODE>(desc.fill_mode);
    state.CullMode = static_cast<D3D11_CULL_MODE>(desc.cull_mode);
    state.FrontCounterClockwise = desc.front_counter_clockwise != 0u;
    state.DepthBias = desc.depth_bias;
    state.DepthBiasClamp = desc.depth_bias_clamp;
    state.SlopeScaledDepthBias = desc.slope_scaled_depth_bias;
    state.DepthClipEnable = desc.depth_clip != 0u;
    state.ScissorEnable = desc.scissor != 0u;
    state.MultisampleEnable = desc.multisample != 0u;
    state.AntialiasedLineEnable = desc.antialiased_line != 0u;
    state.ForcedSampleCount = desc.forced_sample_count;
    state.ConservativeRaster = static_cast<D3D11_CONSERVATIVE_RASTERIZATION_MODE>(desc.conservative);
    ID3D11RasterizerState2 *made = nullptr;
    if (FAILED(device11_->device()->CreateRasterizerState2(&state, &made))) return true;
    return objects_.keep(id, D3dObjectKind::rasterizer_state, made) == Status::ok;
}

bool D3dBackend::on_CreateSampler(uint32_t id, const d3dproto::SamplerDesc &desc)
{
    AV_SCOPE("D3dBackend::on_CreateSampler");
    if (!has_device()) return false;
    D3D11_SAMPLER_DESC sampler = {};
    sampler.Filter = static_cast<D3D11_FILTER>(desc.filter);
    sampler.AddressU = static_cast<D3D11_TEXTURE_ADDRESS_MODE>(desc.address_u);
    sampler.AddressV = static_cast<D3D11_TEXTURE_ADDRESS_MODE>(desc.address_v);
    sampler.AddressW = static_cast<D3D11_TEXTURE_ADDRESS_MODE>(desc.address_w);
    sampler.MipLODBias = desc.mip_lod_bias;
    sampler.MaxAnisotropy = desc.max_anisotropy;
    sampler.ComparisonFunc = static_cast<D3D11_COMPARISON_FUNC>(desc.comparison);
    for (uint32_t index = 0u; index < 4u; index++) sampler.BorderColor[index] = desc.border_color[index];
    sampler.MinLOD = desc.min_lod;
    sampler.MaxLOD = desc.max_lod;
    ID3D11SamplerState *made = nullptr;
    if (FAILED(device11_->device()->CreateSamplerState(&sampler, &made))) return true;
    return objects_.keep(id, D3dObjectKind::sampler, made) == Status::ok;
}

bool D3dBackend::on_CreateQuery(uint32_t id, uint32_t type, uint32_t misc_flags)
{
    AV_SCOPE("D3dBackend::on_CreateQuery");
    if (!has_device() || type > D3D11_QUERY_SO_OVERFLOW_PREDICATE_STREAM3) return false;
    const D3D11_QUERY_DESC query = {static_cast<D3D11_QUERY>(type), misc_flags & D3D11_QUERY_MISC_PREDICATEHINT};
    ID3D11Query *made = nullptr;
    if (FAILED(device11_->device()->CreateQuery(&query, &made))) return true;
    return objects_.keep(id, D3dObjectKind::query, made) == Status::ok;
}

bool D3dBackend::on_SetShader(uint32_t stage, uint32_t shader)
{
    AV_SCOPE("D3dBackend::on_SetShader");
    const D3dObjectKind kind = shader_kind(stage);
    if (!ready() || kind == D3dObjectKind::none) return false;
    IUnknown *const found = objects_.find(shader, kind);
    if (shader != 0u && found == nullptr) return false;
    ID3D11DeviceContext4 *const context = device11_->context();
    switch (stage) {
    case stage_vertex: context->VSSetShader(static_cast<ID3D11VertexShader *>(found), nullptr, 0u); break;
    case stage_hull: context->HSSetShader(static_cast<ID3D11HullShader *>(found), nullptr, 0u); break;
    case stage_domain: context->DSSetShader(static_cast<ID3D11DomainShader *>(found), nullptr, 0u); break;
    case stage_geometry: context->GSSetShader(static_cast<ID3D11GeometryShader *>(found), nullptr, 0u); break;
    case stage_pixel: context->PSSetShader(static_cast<ID3D11PixelShader *>(found), nullptr, 0u); break;
    default: context->CSSetShader(static_cast<ID3D11ComputeShader *>(found), nullptr, 0u); break;
    }
    return true;
}

bool D3dBackend::on_SetConstantBuffers(uint32_t stage, uint32_t start, uint32_t count,
                                       const d3dproto::ConstantBufferBinding *buffers)
{
    AV_SCOPE("D3dBackend::on_SetConstantBuffers");
    if (!ready() || stage >= stage_count) return false;
    ID3D11Buffer *bound[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT] = {};
    UINT first[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT] = {};
    UINT counts[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT] = {};
    for (uint32_t index = 0u; index < count; index++) {
        bound[index] = objects_.find_as<ID3D11Buffer>(buffers[index].buffer, D3dObjectKind::buffer);
        if (buffers[index].buffer != 0u && bound[index] == nullptr) return false;
        first[index] = buffers[index].first_constant;
        counts[index] = buffers[index].num_constants == 0u ? D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT
                                                           : buffers[index].num_constants;
    }
    uint32_t ids[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT] = {};
    for (uint32_t index = 0u; index < count; index++) ids[index] = buffers[index].buffer;
    if (constants_.bind(states_.selected_id(), stage, start, count, ids, bound, first, counts) != Status::ok)
        return false;
    ID3D11DeviceContext4 *const context = device11_->context();
    switch (stage) {
    case stage_vertex: context->VSSetConstantBuffers1(start, count, bound, first, counts); break;
    case stage_hull: context->HSSetConstantBuffers1(start, count, bound, first, counts); break;
    case stage_domain: context->DSSetConstantBuffers1(start, count, bound, first, counts); break;
    case stage_geometry: context->GSSetConstantBuffers1(start, count, bound, first, counts); break;
    case stage_pixel: context->PSSetConstantBuffers1(start, count, bound, first, counts); break;
    default: context->CSSetConstantBuffers1(start, count, bound, first, counts); break;
    }
    return true;
}

bool D3dBackend::on_SetShaderResources(uint32_t stage, uint32_t start, uint32_t count, const uint32_t *views)
{
    AV_SCOPE("D3dBackend::on_SetShaderResources");
    if (!ready() || stage >= stage_count) return false;
    if (!all_of(views, count, D3dObjectKind::shader_resource_view)) return false;
    ID3D11ShaderResourceView *bound[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT] = {};
    for (uint32_t index = 0u; index < count; index++)
        bound[index] = objects_.find_as<ID3D11ShaderResourceView>(views[index], D3dObjectKind::shader_resource_view);
    ID3D11DeviceContext4 *const context = device11_->context();
    switch (stage) {
    case stage_vertex: context->VSSetShaderResources(start, count, bound); break;
    case stage_hull: context->HSSetShaderResources(start, count, bound); break;
    case stage_domain: context->DSSetShaderResources(start, count, bound); break;
    case stage_geometry: context->GSSetShaderResources(start, count, bound); break;
    case stage_pixel: context->PSSetShaderResources(start, count, bound); break;
    default: context->CSSetShaderResources(start, count, bound); break;
    }
    return true;
}

bool D3dBackend::on_SetSamplers(uint32_t stage, uint32_t start, uint32_t count, const uint32_t *samplers)
{
    AV_SCOPE("D3dBackend::on_SetSamplers");
    if (!ready() || stage >= stage_count) return false;
    if (!all_of(samplers, count, D3dObjectKind::sampler)) return false;
    ID3D11SamplerState *bound[D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT] = {};
    for (uint32_t index = 0u; index < count; index++)
        bound[index] = objects_.find_as<ID3D11SamplerState>(samplers[index], D3dObjectKind::sampler);
    ID3D11DeviceContext4 *const context = device11_->context();
    switch (stage) {
    case stage_vertex: context->VSSetSamplers(start, count, bound); break;
    case stage_hull: context->HSSetSamplers(start, count, bound); break;
    case stage_domain: context->DSSetSamplers(start, count, bound); break;
    case stage_geometry: context->GSSetSamplers(start, count, bound); break;
    case stage_pixel: context->PSSetSamplers(start, count, bound); break;
    default: context->CSSetSamplers(start, count, bound); break;
    }
    return true;
}

bool D3dBackend::on_SetComputeUnorderedAccessViews(uint32_t start, uint32_t count, const d3dproto::UavBinding *views)
{
    AV_SCOPE("D3dBackend::on_SetComputeUnorderedAccessViews");
    if (!ready()) return false;
    ID3D11UnorderedAccessView *bound[D3D11_1_UAV_SLOT_COUNT] = {};
    UINT counts[D3D11_1_UAV_SLOT_COUNT] = {};
    for (uint32_t index = 0u; index < count; index++) {
        bound[index] = objects_.find_as<ID3D11UnorderedAccessView>(views[index].view, D3dObjectKind::unordered_access_view);
        if (views[index].view != 0u && bound[index] == nullptr) return false;
        counts[index] = views[index].initial_count;
    }
    device11_->context()->CSSetUnorderedAccessViews(start, count, bound, counts);
    return true;
}

bool D3dBackend::on_SetRenderTargets(uint32_t rtv_count, const uint32_t *rtvs, uint32_t dsv, uint32_t uav_start,
                                     uint32_t uav_count, const d3dproto::UavBinding *uavs)
{
    AV_SCOPE("D3dBackend::on_SetRenderTargets");
    if (!ready() || rtv_count > D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT) return false;
    if (!all_of(rtvs, rtv_count, D3dObjectKind::render_target_view)) return false;
    ID3D11RenderTargetView *targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    for (uint32_t index = 0u; index < rtv_count; index++)
        targets[index] = objects_.find_as<ID3D11RenderTargetView>(rtvs[index], D3dObjectKind::render_target_view);
    ID3D11DepthStencilView *const depth = objects_.find_as<ID3D11DepthStencilView>(dsv, D3dObjectKind::depth_stencil_view);
    if (dsv != 0u && depth == nullptr) return false;
    ID3D11UnorderedAccessView *views[D3D11_1_UAV_SLOT_COUNT] = {};
    UINT counts[D3D11_1_UAV_SLOT_COUNT] = {};
    for (uint32_t index = 0u; index < uav_count; index++) {
        views[index] = objects_.find_as<ID3D11UnorderedAccessView>(uavs[index].view, D3dObjectKind::unordered_access_view);
        if (uavs[index].view != 0u && views[index] == nullptr) return false;
        counts[index] = uavs[index].initial_count;
    }
    if (uav_count == 0u) {
        device11_->context()->OMSetRenderTargetsAndUnorderedAccessViews(
            rtv_count, targets, depth, 0u, D3D11_KEEP_UNORDERED_ACCESS_VIEWS, nullptr, nullptr);
        return true;
    }
    device11_->context()->OMSetRenderTargetsAndUnorderedAccessViews(rtv_count, targets, depth, uav_start, uav_count,
                                                                    views, counts);
    return true;
}

bool D3dBackend::on_SetInputLayout(uint32_t layout)
{
    AV_SCOPE("D3dBackend::on_SetInputLayout");
    ID3D11InputLayout *const found = objects_.find_as<ID3D11InputLayout>(layout, D3dObjectKind::input_layout);
    if (!ready() || (layout != 0u && found == nullptr)) return false;
    device11_->context()->IASetInputLayout(found);
    return true;
}

bool D3dBackend::on_SetVertexBuffers(uint32_t start, uint32_t count, const d3dproto::VertexBufferBinding *buffers)
{
    AV_SCOPE("D3dBackend::on_SetVertexBuffers");
    if (!ready()) return false;
    ID3D11Buffer *bound[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT] = {};
    UINT strides[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT] = {};
    UINT offsets[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT] = {};
    for (uint32_t index = 0u; index < count; index++) {
        bound[index] = objects_.find_as<ID3D11Buffer>(buffers[index].buffer, D3dObjectKind::buffer);
        if (buffers[index].buffer != 0u && bound[index] == nullptr) return false;
        strides[index] = buffers[index].stride;
        offsets[index] = buffers[index].offset;
    }
    device11_->context()->IASetVertexBuffers(start, count, bound, strides, offsets);
    return true;
}

bool D3dBackend::on_SetIndexBuffer(uint32_t buffer, uint32_t format, uint32_t offset)
{
    AV_SCOPE("D3dBackend::on_SetIndexBuffer");
    ID3D11Buffer *const found = objects_.find_as<ID3D11Buffer>(buffer, D3dObjectKind::buffer);
    if (!ready() || (buffer != 0u && found == nullptr) || !DxgiFormatLayout(format).known()) return false;
    device11_->context()->IASetIndexBuffer(found, static_cast<DXGI_FORMAT>(format), offset);
    return true;
}

bool D3dBackend::on_SetTopology(uint32_t topology)
{
    AV_SCOPE("D3dBackend::on_SetTopology");
    if (!ready() || topology > D3D11_PRIMITIVE_TOPOLOGY_32_CONTROL_POINT_PATCHLIST) return false;
    device11_->context()->IASetPrimitiveTopology(static_cast<D3D11_PRIMITIVE_TOPOLOGY>(topology));
    return true;
}

bool D3dBackend::on_SetViewports(uint32_t count, const d3dproto::Viewport *viewports)
{
    AV_SCOPE("D3dBackend::on_SetViewports");
    if (!ready()) return false;
    D3D11_VIEWPORT bound[16] = {};
    for (uint32_t index = 0u; index < count; index++)
        bound[index] = D3D11_VIEWPORT{viewports[index].x,     viewports[index].y,         viewports[index].width,
                                      viewports[index].height, viewports[index].min_depth, viewports[index].max_depth};
    device11_->context()->RSSetViewports(count, bound);
    return true;
}

bool D3dBackend::on_SetScissorRects(uint32_t count, const d3dproto::Rect *rects)
{
    AV_SCOPE("D3dBackend::on_SetScissorRects");
    if (!ready()) return false;
    D3D11_RECT bound[16] = {};
    for (uint32_t index = 0u; index < count; index++)
        bound[index] = D3D11_RECT{rects[index].left, rects[index].top, rects[index].right, rects[index].bottom};
    device11_->context()->RSSetScissorRects(count, bound);
    return true;
}

bool D3dBackend::on_SetBlendState(uint32_t state, const d3dproto::Float4 &factor, uint32_t sample_mask)
{
    AV_SCOPE("D3dBackend::on_SetBlendState");
    ID3D11BlendState *const found = objects_.find_as<ID3D11BlendState>(state, D3dObjectKind::blend_state);
    if (!ready() || (state != 0u && found == nullptr)) return false;
    device11_->context()->OMSetBlendState(found, factor.v, sample_mask);
    return true;
}

bool D3dBackend::on_SetDepthStencilState(uint32_t state, uint32_t stencil_ref)
{
    AV_SCOPE("D3dBackend::on_SetDepthStencilState");
    ID3D11DepthStencilState *const found = objects_.find_as<ID3D11DepthStencilState>(state, D3dObjectKind::depth_stencil_state);
    if (!ready() || (state != 0u && found == nullptr)) return false;
    device11_->context()->OMSetDepthStencilState(found, stencil_ref);
    return true;
}

bool D3dBackend::on_SetRasterizerState(uint32_t state)
{
    AV_SCOPE("D3dBackend::on_SetRasterizerState");
    ID3D11RasterizerState *const found = objects_.find_as<ID3D11RasterizerState>(state, D3dObjectKind::rasterizer_state);
    if (!ready() || (state != 0u && found == nullptr)) return false;
    device11_->context()->RSSetState(found);
    return true;
}

bool D3dBackend::on_SetStreamOutTargets(uint32_t count, const d3dproto::StreamOutTarget *targets)
{
    AV_SCOPE("D3dBackend::on_SetStreamOutTargets");
    if (!ready()) return false;
    ID3D11Buffer *bound[4] = {};
    UINT offsets[4] = {};
    for (uint32_t index = 0u; index < count; index++) {
        bound[index] = objects_.find_as<ID3D11Buffer>(targets[index].buffer, D3dObjectKind::buffer);
        if (targets[index].buffer != 0u && bound[index] == nullptr) return false;
        if (drops_write(targets[index].buffer)) bound[index] = nullptr;
        offsets[index] = targets[index].offset;
    }
    device11_->context()->SOSetTargets(count, bound, offsets);
    return true;
}

bool D3dBackend::on_SetPredication(uint32_t query, uint32_t value)
{
    AV_SCOPE("D3dBackend::on_SetPredication");
    ID3D11Query *const found = objects_.find_as<ID3D11Query>(query, D3dObjectKind::query);
    if (!ready() || (query != 0u && found == nullptr)) return false;
    ID3D11Predicate *predicate = nullptr;
    if (found != nullptr &&
        FAILED(found->QueryInterface(__uuidof(ID3D11Predicate), reinterpret_cast<void **>(&predicate)))) {
        predicate = nullptr;
        if (!predication_refusal_noted_) {
            predication_refusal_noted_ = true;
            lines_.write("a predication by a query the host cannot predicate with was cleared");
        }
    }
    device11_->context()->SetPredication(predicate, value != 0u);
    if (predicate != nullptr) predicate->Release();
    return true;
}

bool D3dBackend::on_SetResourceMinLod(uint32_t resource, float min_lod)
{
    AV_SCOPE("D3dBackend::on_SetResourceMinLod");
    ID3D11Resource *const found = objects_.find_resource(resource);
    if (!ready() || found == nullptr) return false;
    device11_->context()->SetResourceMinLOD(found, min_lod);
    return true;
}

bool D3dBackend::on_Draw(uint32_t vertex_count, uint32_t start_vertex)
{
    AV_SCOPE("D3dBackend::on_Draw");
    if (!ready()) return false;
    device11_->context()->Draw(vertex_count, start_vertex);
    return true;
}

bool D3dBackend::on_DrawIndexed(uint32_t index_count, uint32_t start_index, int32_t base_vertex)
{
    AV_SCOPE("D3dBackend::on_DrawIndexed");
    if (!ready()) return false;
    device11_->context()->DrawIndexed(index_count, start_index, base_vertex);
    return true;
}

bool D3dBackend::on_DrawInstanced(uint32_t vertex_count, uint32_t instance_count, uint32_t start_vertex,
                                  uint32_t start_instance)
{
    AV_SCOPE("D3dBackend::on_DrawInstanced");
    if (!ready()) return false;
    device11_->context()->DrawInstanced(vertex_count, instance_count, start_vertex, start_instance);
    return true;
}

bool D3dBackend::on_DrawIndexedInstanced(uint32_t index_count, uint32_t instance_count, uint32_t start_index,
                                         int32_t base_vertex, uint32_t start_instance)
{
    AV_SCOPE("D3dBackend::on_DrawIndexedInstanced");
    if (!ready()) return false;
    device11_->context()->DrawIndexedInstanced(index_count, instance_count, start_index, base_vertex, start_instance);
    return true;
}

bool D3dBackend::on_DrawAuto()
{
    AV_SCOPE("D3dBackend::on_DrawAuto");
    if (!ready()) return false;
    device11_->context()->DrawAuto();
    return true;
}

bool D3dBackend::on_DrawInstancedIndirect(uint32_t buffer, uint32_t offset)
{
    AV_SCOPE("D3dBackend::on_DrawInstancedIndirect");
    ID3D11Buffer *const found = objects_.find_as<ID3D11Buffer>(buffer, D3dObjectKind::buffer);
    if (!ready() || found == nullptr) return false;
    device11_->context()->DrawInstancedIndirect(found, offset);
    return true;
}

bool D3dBackend::on_DrawIndexedInstancedIndirect(uint32_t buffer, uint32_t offset)
{
    AV_SCOPE("D3dBackend::on_DrawIndexedInstancedIndirect");
    ID3D11Buffer *const found = objects_.find_as<ID3D11Buffer>(buffer, D3dObjectKind::buffer);
    if (!ready() || found == nullptr) return false;
    device11_->context()->DrawIndexedInstancedIndirect(found, offset);
    return true;
}

bool D3dBackend::on_Dispatch(uint32_t x, uint32_t y, uint32_t z)
{
    AV_SCOPE("D3dBackend::on_Dispatch");
    if (!ready()) return false;
    device11_->context()->Dispatch(x, y, z);
    return true;
}

bool D3dBackend::on_DispatchIndirect(uint32_t buffer, uint32_t offset)
{
    AV_SCOPE("D3dBackend::on_DispatchIndirect");
    ID3D11Buffer *const found = objects_.find_as<ID3D11Buffer>(buffer, D3dObjectKind::buffer);
    if (!ready() || found == nullptr) return false;
    device11_->context()->DispatchIndirect(found, offset);
    return true;
}

bool D3dBackend::on_ClearRenderTargetView(uint32_t view, const d3dproto::Float4 &color)
{
    AV_SCOPE("D3dBackend::on_ClearRenderTargetView");
    ID3D11RenderTargetView *const found = objects_.find_as<ID3D11RenderTargetView>(view, D3dObjectKind::render_target_view);
    if (!ready() || found == nullptr) return false;
    device11_->context()->ClearRenderTargetView(found, color.v);
    return true;
}

bool D3dBackend::on_ClearDepthStencilView(uint32_t view, uint32_t flags, float depth, uint32_t stencil)
{
    AV_SCOPE("D3dBackend::on_ClearDepthStencilView");
    ID3D11DepthStencilView *const found = objects_.find_as<ID3D11DepthStencilView>(view, D3dObjectKind::depth_stencil_view);
    if (!ready() || found == nullptr) return false;
    device11_->context()->ClearDepthStencilView(found, flags & (D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL), depth,
                                                static_cast<UINT8>(stencil));
    return true;
}

bool D3dBackend::on_ClearUnorderedAccessViewUint(uint32_t view, const d3dproto::Uint4 &values)
{
    AV_SCOPE("D3dBackend::on_ClearUnorderedAccessViewUint");
    ID3D11UnorderedAccessView *const found =
        objects_.find_as<ID3D11UnorderedAccessView>(view, D3dObjectKind::unordered_access_view);
    if (!ready() || found == nullptr) return false;
    device11_->context()->ClearUnorderedAccessViewUint(found, values.v);
    return true;
}

bool D3dBackend::on_ClearUnorderedAccessViewFloat(uint32_t view, const d3dproto::Float4 &values)
{
    AV_SCOPE("D3dBackend::on_ClearUnorderedAccessViewFloat");
    ID3D11UnorderedAccessView *const found =
        objects_.find_as<ID3D11UnorderedAccessView>(view, D3dObjectKind::unordered_access_view);
    if (!ready() || found == nullptr) return false;
    device11_->context()->ClearUnorderedAccessViewFloat(found, values.v);
    return true;
}

bool D3dBackend::on_ClearView(uint32_t view, const d3dproto::Float4 &color, uint32_t rect_count,
                              const d3dproto::Rect *rects)
{
    AV_SCOPE("D3dBackend::on_ClearView");
    IUnknown *const found = objects_.find_view(view);
    if (!ready() || found == nullptr) return false;
    if (drops_write(view)) return true;
    D3D11_RECT bound[16] = {};
    for (uint32_t index = 0u; index < rect_count; index++)
        bound[index] = D3D11_RECT{rects[index].left, rects[index].top, rects[index].right, rects[index].bottom};
    device11_->context()->ClearView(static_cast<ID3D11View *>(static_cast<void *>(found)), color.v,
                                    rect_count == 0u ? nullptr : bound, rect_count);
    return true;
}

bool D3dBackend::on_Discard(uint32_t id, uint32_t rect_count, const d3dproto::Rect *rects)
{
    AV_SCOPE("D3dBackend::on_Discard");
    D3dObjectKind kind = D3dObjectKind::none;
    IUnknown *const found = objects_.find_any(id, kind);
    if (!ready() || found == nullptr) return false;
    if (drops_write(id)) return true;
    if (kind == D3dObjectKind::texture || kind == D3dObjectKind::buffer) {
        drop_slice(id);
        device11_->context()->DiscardResource(static_cast<ID3D11Resource *>(static_cast<void *>(found)));
        return true;
    }
    if (objects_.find_view(id) == nullptr) return false;
    D3D11_RECT bound[16] = {};
    for (uint32_t index = 0u; index < rect_count; index++)
        bound[index] = D3D11_RECT{rects[index].left, rects[index].top, rects[index].right, rects[index].bottom};
    device11_->context()->DiscardView1(static_cast<ID3D11View *>(static_cast<void *>(found)),
                                       rect_count == 0u ? nullptr : bound, rect_count);
    return true;
}

bool D3dBackend::on_CopyResource(uint32_t destination, uint32_t source)
{
    AV_SCOPE("D3dBackend::on_CopyResource");
    ID3D11Resource *const to = objects_.find_resource(destination);
    ID3D11Resource *const from = objects_.find_resource(source);
    if (!ready() || to == nullptr || from == nullptr) return false;
    if (drops_write(destination)) return true;
    if (!write_back_constants(destination, to) || !write_back_constants(source, from)) return true;
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    to->GetType(&dimension);
    D3D11_BUFFER_DESC whole = {};
    if (dimension == D3D11_RESOURCE_DIMENSION_BUFFER) static_cast<ID3D11Buffer *>(to)->GetDesc(&whole);
    if (dimension != D3D11_RESOURCE_DIMENSION_BUFFER || !copy_buffer_in_pieces(to, 0u, from, 0u, whole.ByteWidth, 0u))
        device11_->context()->CopyResource(to, from);
    pace(copy_bytes(from, nullptr));
    counted(to);
    return true;
}

bool D3dBackend::on_CopySubresourceRegion(uint32_t destination, uint32_t destination_subresource, uint32_t x,
                                          uint32_t y, uint32_t z, uint32_t source, uint32_t source_subresource,
                                          uint32_t has_box, const d3dproto::Box &box, uint32_t copy_flags)
{
    AV_SCOPE("D3dBackend::on_CopySubresourceRegion");
    ID3D11Resource *const to = objects_.find_resource(destination);
    ID3D11Resource *const from = objects_.find_resource(source);
    if (!ready() || to == nullptr || from == nullptr) return false;
    if (drops_write(destination)) return true;
    if (!write_back_constants(destination, to) || !write_back_constants(source, from)) return true;
    if ((copy_flags & D3D11_COPY_DISCARD) != 0u) drop_slice(destination);
    const PairedColumns source_columns(from);
    const D3D11_BOX region = {source_columns.column(box.left), box.top,    box.front,
                              source_columns.column(box.right), box.bottom, box.back};
    x = PairedColumns(to).column(x);
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    from->GetType(&dimension);
    if (dimension == D3D11_RESOURCE_DIMENSION_BUFFER && y == 0u && z == 0u) {
        D3D11_BUFFER_DESC source_desc = {};
        static_cast<ID3D11Buffer *>(from)->GetDesc(&source_desc);
        const uint32_t left = has_box != 0u ? box.left : 0u;
        const uint32_t right = has_box != 0u ? box.right : source_desc.ByteWidth;
        if (right > left && right <= source_desc.ByteWidth &&
            copy_buffer_in_pieces(to, x, from, left, right - left, copy_flags)) {
            pace(right - left);
            counted(to);
            return true;
        }
    }
    device11_->context()->CopySubresourceRegion1(to, destination_subresource, x, y, z, from, source_subresource,
                                                 has_box != 0u ? &region : nullptr,
                                                 copy_flags & (D3D11_COPY_NO_OVERWRITE | D3D11_COPY_DISCARD));
    pace(copy_bytes(from, has_box != 0u ? &region : nullptr));
    counted(to);
    return true;
}

bool D3dBackend::on_BltResource(uint32_t destination, uint32_t destination_subresource, uint32_t destination_left,
                                uint32_t destination_top, uint32_t destination_right, uint32_t destination_bottom,
                                uint32_t source, uint32_t source_subresource, uint32_t source_left,
                                uint32_t source_top, uint32_t source_right, uint32_t source_bottom)
{
    AV_SCOPE("D3dBackend::on_BltResource");
    ID3D11Resource *const to = objects_.find_resource(destination);
    ID3D11Resource *const from = objects_.find_resource(source);
    if (!ready() || to == nullptr || from == nullptr) return false;
    if (drops_write(destination)) return true;
    D3D11_RESOURCE_DIMENSION into_dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    D3D11_RESOURCE_DIMENSION from_dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    to->GetType(&into_dimension);
    from->GetType(&from_dimension);
    if (into_dimension != D3D11_RESOURCE_DIMENSION_TEXTURE2D || from_dimension != D3D11_RESOURCE_DIMENSION_TEXTURE2D ||
        destination_right <= destination_left || destination_bottom <= destination_top || source_right <= source_left ||
        source_bottom <= source_top)
        return false;
    ID3D11Texture2D *const into = static_cast<ID3D11Texture2D *>(to);
    ID3D11Texture2D *const origin = static_cast<ID3D11Texture2D *>(from);
    D3D11_TEXTURE2D_DESC into_desc = {};
    D3D11_TEXTURE2D_DESC from_desc = {};
    into->GetDesc(&into_desc);
    origin->GetDesc(&from_desc);
    const ConversionTarget target(from_desc.Format, into_desc.Format);
    const uint32_t         width = destination_right - destination_left;
    const uint32_t         height = destination_bottom - destination_top;
    const bool             same_size = width == source_right - source_left && height == source_bottom - source_top;
    if (target.raw_copy() && same_size) {
        const D3D11_BOX region = {source_left, source_top, 0u, source_right, source_bottom, 1u};
        device11_->context()->CopySubresourceRegion1(to, destination_subresource, destination_left, destination_top, 0u,
                                                     from, source_subresource, &region, 0u);
        counted(to);
        return true;
    }
    if (!target.convertible() || from_desc.SampleDesc.Count != 1u) return false;
    ID3D11Texture2D *const drawn = device11_->converter().draw(
        device11_->device(), device11_->context(), origin, source_subresource,
        HostFormatConverter::Rectangle{source_left, source_top, source_right, source_bottom}, width, height,
        target.format());
    if (drawn == nullptr) return false;
    device11_->context()->CopySubresourceRegion(to, destination_subresource, destination_left, destination_top, 0u, drawn,
                                                0u, nullptr);
    counted(to);
    return true;
}

uint64_t D3dBackend::copy_bytes(ID3D11Resource *resource, const D3D11_BOX *box) const
{
    AV_SCOPE("D3dBackend::copy_bytes");
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    resource->GetType(&dimension);
    if (box != nullptr) {
        const uint64_t width = box->right > box->left ? box->right - box->left : 0u;
        if (dimension == D3D11_RESOURCE_DIMENSION_BUFFER) return width;
        const uint64_t height = box->bottom > box->top ? box->bottom - box->top : 0u;
        const uint64_t depth = box->back > box->front ? box->back - box->front : 0u;
        return width * height * depth * 4u;
    }
    if (dimension == D3D11_RESOURCE_DIMENSION_BUFFER) {
        D3D11_BUFFER_DESC desc = {};
        static_cast<ID3D11Buffer *>(resource)->GetDesc(&desc);
        return desc.ByteWidth;
    }
    if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
        D3D11_TEXTURE2D_DESC desc = {};
        static_cast<ID3D11Texture2D *>(resource)->GetDesc(&desc);
        return uint64_t{desc.Width} * desc.Height * desc.ArraySize * 4u;
    }
    if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE3D) {
        D3D11_TEXTURE3D_DESC desc = {};
        static_cast<ID3D11Texture3D *>(resource)->GetDesc(&desc);
        return uint64_t{desc.Width} * desc.Height * desc.Depth * 4u;
    }
    return 0u;
}

void D3dBackend::pace(uint64_t bytes)
{
    AV_SCOPE("D3dBackend::pace");
    work_window_.add(bytes);
    if (!work_window_.full()) return;
    device11_->context()->Flush();
    static_cast<void>(work_window_.settle(device11_->vulkan()));
}

void D3dBackend::show_chain(uint64_t surface, ID3D11Texture2D *presented)
{
    AV_SCOPE("D3dBackend::show_chain");
    uint64_t       siblings[FlipChains::member_capacity] = {};
    const uint32_t count = flip_chains_.siblings(surface, siblings, FlipChains::member_capacity);
    for (uint32_t index = 0u; index < count; index++) {
        if (!shares_->opened(siblings[index])) continue;
        static_cast<void>(device11_->show(shares_->domain(), siblings[index], presented));
    }
}

void D3dBackend::counted(ID3D11Resource *destination)
{
    AV_SCOPE("D3dBackend::counted");
    shares_->written(SurfaceIdentity(destination).surface());
}

bool D3dBackend::on_ResolveSubresource(uint32_t destination, uint32_t destination_subresource, uint32_t source,
                                       uint32_t source_subresource, uint32_t format)
{
    AV_SCOPE("D3dBackend::on_ResolveSubresource");
    ID3D11Resource *const to = objects_.find_resource(destination);
    ID3D11Resource *const from = objects_.find_resource(source);
    if (!ready() || to == nullptr || from == nullptr || !DxgiFormatLayout(format).known()) return false;
    if (drops_write(destination)) return true;
    device11_->context()->ResolveSubresource(to, destination_subresource, from, source_subresource,
                                             static_cast<DXGI_FORMAT>(format));
    return true;
}

bool D3dBackend::on_GenerateMips(uint32_t view)
{
    AV_SCOPE("D3dBackend::on_GenerateMips");
    ID3D11ShaderResourceView *const found = objects_.find_as<ID3D11ShaderResourceView>(view, D3dObjectKind::shader_resource_view);
    if (!ready() || found == nullptr) return false;
    if (drops_write(view)) return true;
    device11_->context()->GenerateMips(found);
    return true;
}

bool D3dBackend::on_CopyStructureCount(uint32_t destination, uint32_t offset, uint32_t source_view)
{
    AV_SCOPE("D3dBackend::on_CopyStructureCount");
    ID3D11Buffer *const to = objects_.find_as<ID3D11Buffer>(destination, D3dObjectKind::buffer);
    ID3D11UnorderedAccessView *const from =
        objects_.find_as<ID3D11UnorderedAccessView>(source_view, D3dObjectKind::unordered_access_view);
    if (!ready() || to == nullptr || from == nullptr) return false;
    if (drops_write(destination)) return true;
    device11_->context()->CopyStructureCount(to, offset, from);
    return true;
}

bool D3dBackend::on_UpdateSubresource(uint32_t resource, uint32_t subresource, uint32_t has_box,
                                      const d3dproto::Box &guest_box, uint32_t row_pitch, uint32_t depth_pitch,
                                      uint32_t copy_flags, const uint8_t *data, uint64_t data_size)
{
    AV_SCOPE("D3dBackend::on_UpdateSubresource");
    ID3D11Resource *const found = objects_.find_resource(resource);
    if (!ready() || found == nullptr || data == nullptr) return false;
    if (drops_write(resource)) return true;
    uint32_t width = 0u, height = 0u, depth = 0u, format = 0u;
    if (!extent_of(found, subresource, width, height, depth, format)) return false;
    const PairedColumns columns(found);
    d3dproto::Box       box = guest_box;
    box.left = columns.column(guest_box.left);
    box.right = columns.column(guest_box.right);
    const DxgiFormatLayout layout(format);
    // A box of a block-compressed level ends on a block, which lies past a level whose size is not whole blocks;
    // the host takes the box up to the level's own edge.
    const uint32_t level_width = width, level_height = height;
    if (has_box != 0u) {
        const uint64_t blocks_wide = (uint64_t{width} + layout.element_width() - 1u) / layout.element_width();
        const uint64_t blocks_tall = (uint64_t{height} + layout.element_height() - 1u) / layout.element_height();
        if (box.right <= box.left || box.bottom <= box.top || box.back <= box.front ||
            box.right > blocks_wide * layout.element_width() || box.bottom > blocks_tall * layout.element_height() ||
            box.left >= width || box.top >= height || box.back > depth)
            return false;
        width = box.right - box.left;
        height = box.bottom - box.top;
        depth = box.back - box.front;
    }
    const uint64_t         row = layout.copied_row_bytes(width);
    if (!PitchedExtent(row, layout.rows(height), depth, row_pitch, depth_pitch).within(data_size)) return false;
    if (update_dynamic_buffer(resource, found, has_box != 0u ? box.left : 0u, data, row, copy_flags)) return true;
    if ((copy_flags & D3D11_COPY_DISCARD) != 0u) drop_slice(resource);
    const D3D11_BOX region = {box.left, box.top, box.front, box.right < level_width ? box.right : level_width,
                              box.bottom < level_height ? box.bottom : level_height, box.back};
    const D3D11_BOX whole = has_box != 0u ? region : D3D11_BOX{0u, 0u, 0u, width, height, depth};
    const WidenedTexture wide(found);
    if (wide.widened()) {
        update_widened(found, subresource, whole, row_pitch, depth_pitch, wide.fourth(format), data);
        return true;
    }
    if (update_in_pieces(found, subresource, whole, layout, row_pitch, depth_pitch, copy_flags, data)) return true;
    device11_->context()->UpdateSubresource1(found, subresource, has_box != 0u ? &region : nullptr, data, row_pitch,
                                             depth_pitch, copy_flags & (D3D11_COPY_NO_OVERWRITE | D3D11_COPY_DISCARD));
    return true;
}

void D3dBackend::update_widened(ID3D11Resource *resource, uint32_t subresource, const D3D11_BOX &whole,
                                uint32_t row_pitch, uint32_t depth_pitch, uint32_t fourth, const uint8_t *data)
{
    AV_SCOPE("D3dBackend::update_widened");
    constexpr uint32_t told_texel = 12u;
    const uint32_t width = whole.right - whole.left;
    const uint32_t columns = width < WidenedRows::most_texels ? width : WidenedRows::most_texels;
    const uint32_t rows_a_piece = WidenedRows::most_texels / columns;
    for (uint32_t slice = whole.front; slice < whole.back; slice++)
        for (uint32_t top = whole.top; top < whole.bottom; top += rows_a_piece)
            for (uint32_t left = whole.left; left < whole.right; left += columns) {
                const uint32_t rows = whole.bottom - top < rows_a_piece ? whole.bottom - top : rows_a_piece;
                const uint32_t count = whole.right - left < columns ? whole.right - left : columns;
                const uint8_t *const from = data + uint64_t{slice - whole.front} * depth_pitch +
                                            uint64_t{top - whole.top} * row_pitch + uint64_t{left - whole.left} * told_texel;
                const uint8_t *const texels = widened_rows_.fill(from, row_pitch, count, rows, fourth);
                const D3D11_BOX part = {left, top, slice, left + count, top + rows, slice + 1u};
                if (texels == nullptr) return;
                device11_->context()->UpdateSubresource1(resource, subresource, &part, texels, widened_rows_.row_bytes(count),
                                                         widened_rows_.row_bytes(count) * rows, 0u);
            }
}

bool D3dBackend::update_in_pieces(ID3D11Resource *resource, uint32_t subresource, const D3D11_BOX &whole,
                                  const DxgiFormatLayout &layout, uint32_t row_pitch, uint32_t depth_pitch,
                                  uint32_t copy_flags, const uint8_t *data)
{
    AV_SCOPE("D3dBackend::update_in_pieces");
    if (layout.planar()) return false;
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    resource->GetType(&dimension);
    const bool     buffer = dimension == D3D11_RESOURCE_DIMENSION_BUFFER;
    const uint32_t slices = whole.back - whole.front;
    const uint32_t texel_rows = whole.bottom - whole.top;
    const bool     by_slices = !buffer && slices > 1u;
    const uint64_t units = buffer ? whole.right - whole.left : by_slices ? slices : layout.rows(texel_rows);
    const uint64_t unit_bytes = buffer ? 1u : by_slices ? depth_pitch : row_pitch;
    BoundedTransfer pieces(units, unit_bytes);
    if (!pieces.split()) return false;
    uint64_t first = 0u, count = 0u;
    uint32_t flags = copy_flags;
    while (pieces.next(first, count)) {
        D3D11_BOX part = whole;
        const uint8_t *source = data;
        if (buffer) {
            part.left = whole.left + static_cast<uint32_t>(first);
            part.right = part.left + static_cast<uint32_t>(count);
            source = data + first;
        } else if (by_slices) {
            part.front = whole.front + static_cast<uint32_t>(first);
            part.back = part.front + static_cast<uint32_t>(count);
            source = data + first * depth_pitch;
        } else {
            part.top = whole.top + static_cast<uint32_t>(first) * layout.element_height();
            part.bottom = whole.bottom < part.top + static_cast<uint32_t>(count) * layout.element_height()
                              ? whole.bottom
                              : part.top + static_cast<uint32_t>(count) * layout.element_height();
            source = data + first * row_pitch;
        }
        device11_->context()->UpdateSubresource1(resource, subresource, &part, source, row_pitch, depth_pitch,
                                                 flags & (D3D11_COPY_NO_OVERWRITE | D3D11_COPY_DISCARD));
        flags &= ~static_cast<uint32_t>(D3D11_COPY_DISCARD);
        device11_->context()->Flush();
    }
    return true;
}

bool D3dBackend::copy_buffer_in_pieces(ID3D11Resource *to, uint32_t to_x, ID3D11Resource *from, uint32_t from_x,
                                       uint64_t bytes, uint32_t copy_flags)
{
    AV_SCOPE("D3dBackend::copy_buffer_in_pieces");
    BoundedTransfer pieces(bytes, 1u);
    if (!pieces.split()) return false;
    uint64_t first = 0u, count = 0u;
    uint32_t flags = copy_flags;
    while (pieces.next(first, count)) {
        const D3D11_BOX part = {from_x + static_cast<uint32_t>(first), 0u, 0u,
                                from_x + static_cast<uint32_t>(first + count), 1u, 1u};
        device11_->context()->CopySubresourceRegion1(to, 0u, to_x + static_cast<uint32_t>(first), 0u, 0u, from, 0u,
                                                     &part, flags & (D3D11_COPY_NO_OVERWRITE | D3D11_COPY_DISCARD));
        flags &= ~static_cast<uint32_t>(D3D11_COPY_DISCARD);
        device11_->context()->Flush();
    }
    return true;
}

bool D3dBackend::update_dynamic_buffer(uint32_t id, ID3D11Resource *resource, uint32_t offset, const uint8_t *data,
                                       uint64_t bytes, uint32_t copy_flags)
{
    AV_SCOPE("D3dBackend::update_dynamic_buffer");
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    resource->GetType(&dimension);
    if (dimension != D3D11_RESOURCE_DIMENSION_BUFFER) return false;
    D3D11_BUFFER_DESC desc = {};
    static_cast<ID3D11Buffer *>(resource)->GetDesc(&desc);
    if (desc.Usage != D3D11_USAGE_DYNAMIC || offset + bytes > desc.ByteWidth) return false;
    ID3D11Buffer *const buffer = static_cast<ID3D11Buffer *>(resource);
    if ((copy_flags & D3D11_COPY_DISCARD) != 0u) drop_slice(id);
    if ((copy_flags & D3D11_COPY_DISCARD) != 0u && offset == 0u &&
        constants_.update(device11_->device(), device11_->context(), states_.selected_id(), id, buffer, data,
                          static_cast<uint32_t>(bytes)))
        return true;
    if (!write_back_constants(id, resource)) return true;
    const D3D11_MAP map = (copy_flags & D3D11_COPY_DISCARD) != 0u ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE;
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    ID3D11DeviceContext4 *const context = device11_->context();
    if (FAILED(context->Map(resource, 0u, map, 0u, &mapped)) || mapped.pData == nullptr) return false;
    __builtin_memcpy(static_cast<uint8_t *>(mapped.pData) + offset, data, bytes);
    context->Unmap(resource, 0u);
    return true;
}

bool D3dBackend::on_QueryBufferSlices11(uint32_t &supported)
{
    AV_SCOPE("D3dBackend::on_QueryBufferSlices11");
    const bool marked = device11_ != nullptr && device11_->slices() && !mark_refused_ && marks_batches();
    supported = static_cast<uint32_t>(marked ? BufferSliceSupport::multi_block : BufferSliceSupport::none);
    return true;
}

bool D3dBackend::on_BindBufferSlice(uint32_t resource, uint64_t memory, uint64_t offset, uint64_t bytes)
{
    AV_SCOPE("D3dBackend::on_BindBufferSlice");
    if (memory == 0u) return detach_buffer_slice(resource, offset, bytes);
    ID3D11Resource *const     found = objects_.find_resource(resource);
    SourceMemory *const       store = imports_ != nullptr ? imports_->named(memory) : nullptr;
    uint8_t *const            slice = store != nullptr ? store->at(offset, bytes) : nullptr;
    if (!ready() || found == nullptr || !device11_->slices() || mark_refused_ || !dynamic_buffer(found) || offset % 4u != 0u)
        return false;
    const VulkanBuffer *const storage = slice != nullptr ? slices_.bind(*device11_, progress11_, *store) : nullptr;
    if (storage == nullptr) {
        static_cast<void>(detach_buffer_slice(resource, 0u, 0u));
        return false;
    }
    auto *const buffer = static_cast<ID3D11Buffer *>(found);
    if (!write_back_constants(resource, found)) return true;
    SliceBindings::Binding previous = {};
    const bool             had_previous = slices_.leave(resource, previous);
    const auto             abandon = [this, buffer, had_previous, &previous]() {
        if (had_previous) static_cast<void>(leave_slice(buffer, previous));
    };
    if (slices_.attach({resource, store, slice, bytes, device11_}) != Status::ok) {
        abandon();
        return false;
    }
    if (device11_->bind_storage(buffer, *storage, offset, bytes, slice)) return true;
    drop_slice(resource);
    abandon();
    return false;
}

bool D3dBackend::detach_buffer_slice(uint32_t resource, uint64_t offset, uint64_t bytes)
{
    AV_SCOPE("D3dBackend::detach_buffer_slice");
    ID3D11Resource *const found = objects_.find_resource(resource);
    if (!ready() || found == nullptr || offset != 0u || bytes != 0u || !dynamic_buffer(found)) return false;
    SliceBindings::Binding was = {};
    if (!slices_.bound(resource, was)) return true;
    if (!leave_slice(static_cast<ID3D11Buffer *>(found), was)) return false;
    drop_slice(resource);
    return true;
}

bool D3dBackend::marks_batches()
{
    AV_SCOPE("D3dBackend::marks_batches");
    if (progress11_.fence() == nullptr) progress11_.adopt(device11_->make_fence(progress11_.marked()));
    return progress11_.fence() != nullptr;
}

bool D3dBackend::dynamic_buffer(ID3D11Resource *resource) const
{
    AV_SCOPE("D3dBackend::dynamic_buffer");
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    resource->GetType(&dimension);
    if (dimension != D3D11_RESOURCE_DIMENSION_BUFFER) return false;
    D3D11_BUFFER_DESC desc = {};
    static_cast<ID3D11Buffer *>(resource)->GetDesc(&desc);
    return desc.Usage == D3D11_USAGE_DYNAMIC;
}

void D3dBackend::await_gpu_unlocked()
{
    AV_SCOPE("D3dBackend::await_gpu_unlocked");
    constexpr uint64_t deadline_nanoseconds = 2000000000u;
    if (progress11_.fence() == nullptr) progress11_.adopt(device11_->make_fence(progress11_.marked()));
    if (!device11_->signal(progress11_.fence(), progress11_.next())) return;
    progress11_.signalled();
    published_.flushed();
    device11_->unlock();
    PollBudget polls(clock_, 0u, readback_pause_nanoseconds, deadline_nanoseconds);
    while (polls.next())
        if (!progress11_.pending() || device11_->lost()) break;
    device11_->lock(states_.selected());
}

// Called with the device lock held; returns with it held and the session's state selected again, whichever
// session took the lock between tries.
HRESULT D3dBackend::map_when_copied(ID3D11Resource *staging, uint32_t subresource, D3D11_MAPPED_SUBRESOURCE &mapped)
{
    AV_SCOPE("D3dBackend::map_when_copied");
    constexpr uint64_t backstop_nanoseconds = 10000000000u;
    constexpr uint64_t nanoseconds_per_ms = 1000000u;
    const uint64_t     started = clock_.now_nanoseconds();
    HRESULT    result = device11_->context()->Map(staging, subresource, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
    // A Map that may not wait leaves the flush to DXVK's heuristic, which never flushes for it under
    // d3d11.reproducibleCommandStream: a copy not yet submitted (signal failed in await_gpu_unlocked) would wait
    // out the backstop.
    const bool waited = result == DXGI_ERROR_WAS_STILL_DRAWING;
    if (waited) device11_->context()->Flush();
    PollBudget polls(clock_, 0u, readback_pause_nanoseconds, backstop_nanoseconds);
    while (result == DXGI_ERROR_WAS_STILL_DRAWING && !device11_->lost()) {
        device11_->unlock();
        const bool waiting = polls.next();
        device11_->lock(nullptr);
        if (!waiting) break;
        result = device11_->context()->Map(staging, subresource, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
    }
    device11_->select(states_.selected());
    // The runtime's Map can report the loss before the device's sessions are told of it.
    const bool removed = result == DXGI_ERROR_DEVICE_REMOVED;
    if (!waited || (result != DXGI_ERROR_WAS_STILL_DRAWING && !removed)) return result;
    const uint64_t waited_ms = (clock_.now_nanoseconds() - started) / nanoseconds_per_ms;
    if (removed || device11_->lost()) {
        LogLine(lines_)
            .text("a readback's copy was not done when the device was lost, after ")
            .number(waited_ms)
            .text(" ms of waiting: the readback is answered with DXGI_ERROR_DEVICE_REMOVED")
            .write();
        return DXGI_ERROR_DEVICE_REMOVED;
    }
    LogLine(lines_)
        .text("a readback's copy was still not done after ")
        .number(waited_ms)
        .text(" ms on a device not reported lost: the readback is answered with DXGI_ERROR_WAS_STILL_DRAWING")
        .write();
    return result;
}

bool D3dBackend::on_PresentPoint(uint32_t resource, uint32_t subresource, uint32_t point)
{
    AV_SCOPE("D3dBackend::on_PresentPoint");
    ID3D11Resource *const found = objects_.find_resource(resource);
    if (!ready() || found == nullptr) return false;
    const SurfacePoint frame(SurfaceIdentity(found).surface(), point);
    must_signal_ = true;
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    found->GetType(&dimension);
    if (point == 0u) {
        if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D && frame.surface() != 0u &&
            !device11_->show(shares_->domain(), frame.surface(), static_cast<ID3D11Texture2D *>(found)) &&
            !show_refused_) {
            LogLine(lines_).text("a flip of surface ").hex(frame.surface(), 16u).text(" has no copy to show: DWM reads the buffer itself").write();
            show_refused_ = true;
        }
        if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D && frame.surface() != 0u)
            show_chain(frame.surface(), static_cast<ID3D11Texture2D *>(found));
        return true;
    }
    if (surfaces_ == nullptr) return true;
    uint32_t   width = 0u, height = 0u, depth = 0u, format = 0u;
    const bool texture = dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D &&
                         extent_of(found, subresource, width, height, depth, format);
    PresentedTexture presented(*device11_, texture ? static_cast<ID3D11Texture2D *>(found) : nullptr, subresource,
                               width, height, format);
    surfaces_->stage(frame, SharedSurfaces::Staging::every_present, presented);
    return true;
}

// A read the guest gave less room than the subresource holds means the guest and the host disagree about the
// subresource: a driver bug, answered as one so the guest removes its device instead of taking it for memory the host
// lacks and failing the map again on every try.
bool D3dBackend::on_ReadSubresource(uint32_t resource, uint32_t subresource, uint32_t &hresult, uint32_t &row_pitch,
                                    uint32_t &depth_pitch, uint8_t *data, uint64_t data_capacity, uint64_t &data_size)
{
    AV_SCOPE("D3dBackend::on_ReadSubresource");
    uint64_t total = 0u;
    if (!read_packed(resource, subresource, 0u, hresult, row_pitch, depth_pitch, data, data_capacity, data_size, total))
        return false;
    if (hresult == static_cast<uint32_t>(S_OK) && total > data_capacity) {
        if (!read_room_disagreement_noted_)
            lines_.write("a read the guest gave less room than the subresource holds: guest and host disagree on its size");
        read_room_disagreement_noted_ = true;
        hresult = static_cast<uint32_t>(DXGI_ERROR_DRIVER_INTERNAL_ERROR);
        data_size = 0u;
    }
    return true;
}

bool D3dBackend::on_ReadSubresourceRange(uint32_t resource, uint32_t subresource, uint64_t offset, uint32_t &hresult,
                                         uint32_t &row_pitch, uint32_t &depth_pitch, uint8_t *data,
                                         uint64_t data_capacity, uint64_t &data_size)
{
    AV_SCOPE("D3dBackend::on_ReadSubresourceRange");
    uint64_t total = 0u;
    if (!read_packed(resource, subresource, offset, hresult, row_pitch, depth_pitch, data, data_capacity, data_size, total))
        return false;
    if (hresult == static_cast<uint32_t>(S_OK) && offset > total) {
        hresult = static_cast<uint32_t>(E_INVALIDARG);
        data_size = 0u;
    }
    return true;
}

bool D3dBackend::read_packed(uint32_t resource, uint32_t subresource, uint64_t offset, uint32_t &hresult,
                             uint32_t &row_pitch, uint32_t &depth_pitch, uint8_t *data, uint64_t data_capacity,
                             uint64_t &data_size, uint64_t &total)
{
    AV_SCOPE("D3dBackend::read_packed");
    hresult = static_cast<uint32_t>(E_FAIL);
    row_pitch = 0u;
    depth_pitch = 0u;
    data_size = 0u;
    total = 0u;
    ID3D11Resource *const found = objects_.find_resource(resource);
    if (ready() && found == nullptr && refused_creates_.holds(resource)) {
        hresult = refused_creates_.hresult_of(resource);
        return true;
    }
    if (!ready() || found == nullptr) return false;
    if (!write_back_constants(resource, found)) {
        hresult = static_cast<uint32_t>(E_OUTOFMEMORY);
        return true;
    }
    uint32_t width = 0u, height = 0u, depth = 0u, format = 0u;
    if (!extent_of(found, subresource, width, height, depth, format)) return false;
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    found->GetType(&dimension);
    const DxgiFormatLayout layout(format);
    const ReadWindow       window(layout, dimension == D3D11_RESOURCE_DIMENSION_BUFFER, width, height, depth, offset,
                                  data_capacity);
    D3D11_BOX              staged = {};
    window.box(staged);
    const WidenedTexture wide(found);
    const bool           in_place = maps_for_reading(found, dimension);
    ID3D11Resource      *staging = found;
    if (in_place) found->AddRef();
    const HRESULT   made = in_place ? S_OK : staging_for(found, subresource, staged.right - staged.left, staged.bottom - staged.top,
                                       staged.back - staged.front, wide.stored(format), staging);
    if (FAILED(made)) {
        hresult = static_cast<uint32_t>(made);
        return true;
    }
    if (!in_place) {
        device11_->begin_own_work();
        device11_->context()->CopySubresourceRegion(staging, 0u, 0u, 0u, 0u, found, subresource, &staged);
        device11_->end_own_work();
        await_gpu_unlocked();
    }
    if (device11_->lost()) {
        staging->Release();
        hresult = static_cast<uint32_t>(DXGI_ERROR_DEVICE_REMOVED);
        return true;
    }
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    const uint32_t mapped_subresource = in_place ? subresource : 0u;
    const HRESULT  result = map_when_copied(staging, mapped_subresource, mapped);
    if (FAILED(result)) {
        staging->Release();
        hresult = static_cast<uint32_t>(result);
        return true;
    }
    total = window.total();
    const uint64_t origin = in_place ? window.origin(mapped.RowPitch, mapped.DepthPitch) : 0u;
    const uint8_t *const bytes = static_cast<const uint8_t *>(mapped.pData) + origin;
    if (wide.widened()) {
        const uint64_t told_row = layout.copied_row_bytes(staged.right - staged.left);
        const uint64_t told_slice = told_row * layout.rows(staged.bottom - staged.top);
        NarrowedRows   narrowed(told_row, told_slice, mapped.RowPitch, mapped.DepthPitch);
        narrowed.open(bytes);
        data_size = window.copy(narrowed, data, told_row, told_slice);
    } else {
        rows_->open(bytes);
        data_size = window.copy(*rows_, data, mapped.RowPitch, mapped.DepthPitch);
    }
    hresult = static_cast<uint32_t>(S_OK);
    device11_->context()->Unmap(staging, mapped_subresource);
    staging->Release();
    row_pitch = window.row_bytes();
    depth_pitch = window.slice_bytes();
    return true;
}

bool D3dBackend::on_BeginQuery(uint32_t query)
{
    AV_SCOPE("D3dBackend::on_BeginQuery");
    ID3D11Query *const found = objects_.find_as<ID3D11Query>(query, D3dObjectKind::query);
    if (!ready() || found == nullptr) return false;
    device11_->context()->Begin(found);
    return true;
}

bool D3dBackend::on_EndQuery(uint32_t query)
{
    AV_SCOPE("D3dBackend::on_EndQuery");
    ID3D11Query *const found = objects_.find_as<ID3D11Query>(query, D3dObjectKind::query);
    const bool         usable = ready() && found != nullptr;
    if (usable) device11_->context()->End(found);
    if (published_.ended(query, usable ? found : nullptr) != Status::ok) return false;
    return usable;
}

bool D3dBackend::on_BindQueryResults(uint64_t offset, uint32_t slots)
{
    AV_SCOPE("D3dBackend::on_BindQueryResults");
    constexpr uint32_t most_slots = 4096u;
    if (slots > most_slots) return false;
    return published_.bind(offset, slots);
}

bool D3dBackend::on_GetQueryData(uint32_t query, uint32_t flags, uint32_t &ready_out, uint8_t *data,
                                 uint64_t data_capacity, uint64_t &data_size)
{
    AV_SCOPE("D3dBackend::on_GetQueryData");
    ready_out = 0u;
    data_size = 0u;
    ID3D11Query *const found = objects_.find_as<ID3D11Query>(query, D3dObjectKind::query);
    if (!ready() || found == nullptr) return false;
    const UINT size = found->GetDataSize();
    if (size > data_capacity) return false;
    constexpr uint64_t patience_ns = 1000000u;
    const UINT         donotflush = flags & D3D11_ASYNC_GETDATA_DONOTFLUSH;
    PollBudget         polls(clock_, 0u, 0u, patience_ns);
    UINT               asked = donotflush;
    HRESULT            result = S_FALSE;
    while (polls.next()) {
        result = device11_->context()->GetData(found, size == 0u ? nullptr : data, size, asked);
        if (result != S_FALSE || donotflush != 0u) break;
        asked = D3D11_ASYNC_GETDATA_DONOTFLUSH;
    }
    if (result == S_OK) {
        ready_out = 1u;
        data_size = size;
    }
    return true;
}

bool D3dBackend::invariants_hold() const
{
    AV_SCOPE("D3dBackend::invariants_hold");
    if (!objects_.invariants_hold()) return false;
    if (!states_.invariants_hold() || !batches_.invariants_hold()) return false;
    if (device11_ == nullptr) return states_.count() == 0u && objects_.count() == 0u;
    return true;
}


bool D3dBackend::on_ResourceTiling11(uint32_t resource, uint32_t &tiles, uint32_t &packed_mips,
                                     uint32_t &packed_tiles)
{
    AV_SCOPE("D3dBackend::on_ResourceTiling11");
    return ready() && tiles_.tiling(*device11_->device(), resource, tiles, packed_mips, packed_tiles);
}

bool D3dBackend::on_UpdateTileMappings11(uint32_t resource, uint32_t region_count,
                                         const d3dproto::TileRegion *regions, uint32_t pool, uint32_t range_count,
                                         const d3dproto::TileRange *ranges, uint32_t flags)
{
    AV_SCOPE("D3dBackend::on_UpdateTileMappings11");
    return ready() &&
           tiles_.update_mappings(*device11_->context(), resource, region_count, regions, pool, range_count, ranges,
                                  flags);
}

bool D3dBackend::on_CopyTileMappings11(uint32_t destination, const d3dproto::TileCoordinate &destination_start,
                                       uint32_t source, const d3dproto::TileCoordinate &source_start,
                                       const d3dproto::TileSize &size, uint32_t flags)
{
    AV_SCOPE("D3dBackend::on_CopyTileMappings11");
    return ready() &&
           tiles_.copy_mappings(*device11_->context(), destination, destination_start, source, source_start, size,
                                flags);
}

bool D3dBackend::on_CopyTiles11(uint32_t resource, const d3dproto::TileCoordinate &start,
                                const d3dproto::TileSize &size, uint32_t buffer, uint64_t buffer_offset,
                                uint32_t flags)
{
    AV_SCOPE("D3dBackend::on_CopyTiles11");
    return ready() && tiles_.copy(*device11_->context(), resource, start, size, buffer, buffer_offset, flags);
}

bool D3dBackend::on_UpdateTiles11(uint32_t resource, const d3dproto::TileCoordinate &start,
                                  const d3dproto::TileSize &size, uint32_t flags, const uint8_t *data,
                                  uint64_t data_size)
{
    AV_SCOPE("D3dBackend::on_UpdateTiles11");
    return ready() && tiles_.update(*device11_->context(), resource, start, size, flags, data, data_size);
}

bool D3dBackend::on_ResizeTilePool11(uint32_t pool, uint64_t bytes)
{
    AV_SCOPE("D3dBackend::on_ResizeTilePool11");
    if (!ready()) return false;
    const uint64_t wanted = ResourceFootprint(bytes, ResourceMisc::tile_pool_bit).leased(0u);
    const uint64_t held = leased_.charged(pool);
    leased_.charge(wanted > held ? wanted - held : 0u);
    const ScopeExit settled([this] { leased_.settle(); });
    if (!tiles_.resize(*device11_->context(), pool, bytes)) return false;
    leased_.recharge(pool, wanted);
    return true;
}

bool D3dBackend::on_TiledResourceBarrier11(uint32_t before, uint32_t after)
{
    AV_SCOPE("D3dBackend::on_TiledResourceBarrier11");
    return ready() && tiles_.barrier(*device11_->context(), before, after);
}

}
