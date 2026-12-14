// THIS FILE IS GENERATED. DO NOT EDIT.
// Regenerate with: python -m av_codegen.d3d --xml tools/codegen/registry/d3d12.toml --out ...

#include "proto/generated/d3d12/d3d12_dispatch_client.h"

#include "core/trace/function_scope.hpp"
#include "proto/client/client_blob_arena.hpp"
#include "proto/generated/d3d12/d3d12_protocol_ids.h"
#include "proto/client/sync_call_scope.hpp"

namespace av::d3d12proto {

namespace {

constexpr uint64_t inline_bytes = 4096u;
constexpr uint64_t inline_reply_bytes = 32768u;
constexpr uint8_t tag_inline = 0u;
constexpr uint8_t tag_blob = 1u;

bool put_bytes(::av::ClientTransport& t, ::av::WireWriter& b, const void* data, uint64_t size) {
    if (size != 0u && data == nullptr) return false;
    b.write_pod<uint64_t>(size);
    ::av::ClientBlobArena& arena = t.blobs();
    if (size > inline_bytes) {
        if (arena.ready()) {
            const ::av::ClientBlobLease lease = arena.take(static_cast<size_t>(size));
            if (lease.taken()) {
                __builtin_memcpy(lease.data(), data, static_cast<size_t>(size));
                b.write_pod<uint8_t>(tag_blob);
                b.write_pod<uint64_t>(lease.offset());
                return true;
            }
        }
        t.note(::av::ChannelCounter::inline_bulk, 1u);
    }
    b.write_pod<uint8_t>(tag_inline);
    if (size != 0u) b.write(data, static_cast<size_t>(size));
    return b.status() == ::av::Status::ok;
}

bool ask_bytes(::av::ClientTransport& t, ::av::WireWriter& b, void* data, uint64_t capacity,
               ::av::ClientBlobLease& lease) {
    if (capacity != 0u && data == nullptr) return false;
    b.write_pod<uint64_t>(capacity);
    ::av::ClientBlobArena& arena = t.blobs();
    if (capacity > inline_reply_bytes) {
        if (!arena.ready()) return false;
        lease = arena.take(static_cast<size_t>(capacity));
        if (!lease.taken()) return false;
        b.write_pod<uint8_t>(tag_blob);
        b.write_pod<uint64_t>(lease.offset());
        return true;
    }
    b.write_pod<uint8_t>(tag_inline);
    return true;
}

/* A command given up before it was sent still ends its call: a transport
   that lent the writer under a lock lets the lock go there. */
[[maybe_unused]] bool abandon(::av::ClientTransport& t) {
    t.end_call();
    return false;
}

bool take_bytes(::av::WireReader& r, void* data, uint64_t capacity, const ::av::ClientBlobLease& lease,
                uint64_t* size) {
    uint64_t answered = 0u;
    if (!r.read_pod(answered) || answered > capacity) return false;
    if (lease.taken()) {
        if (answered != 0u) __builtin_memcpy(data, lease.data(), static_cast<size_t>(answered));
    } else if (answered != 0u && !r.read(data, static_cast<size_t>(answered))) {
        return false;
    }
    if (size != nullptr) *size = answered;
    return true;
}

}  // namespace

bool av_d3d12_OpenDevice12(::av::ClientTransport& t, uint32_t flags, uint32_t* hresult) {
    AV_SCOPE("av_d3d12_OpenDevice12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(flags);
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_OpenDevice12, b, r) != ::av::TransportResult::ok) return false;
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (hresult != nullptr) *hresult = value; }
    return r.remaining() == 0u;
}

bool av_d3d12_Destroy12(::av::ClientTransport& t, uint32_t object) {
    AV_SCOPE("av_d3d12_Destroy12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(object);
    return t.send_async(kCmd_Destroy12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_Finish12(::av::ClientTransport& t, uint32_t* hresult) {
    AV_SCOPE("av_d3d12_Finish12");
    ::av::WireWriter b = t.request_writer();
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_Finish12, b, r) != ::av::TransportResult::ok) return false;
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (hresult != nullptr) *hresult = value; }
    return r.remaining() == 0u;
}

bool av_d3d12_QueryCaps12(::av::ClientTransport& t, uint32_t* hresult, Caps12* caps, void* formats, uint64_t formats_capacity, uint64_t* formats_size) {
    AV_SCOPE("av_d3d12_QueryCaps12");
    const uint64_t blob_sizes[] = {formats_capacity > inline_reply_bytes ? formats_capacity : 0u};
    ::av::WireWriter b = (blob_sizes[0]) != 0u ? t.request_writer_with_room(blob_sizes, 1u) : t.request_writer();
    ::av::ClientBlobLease formats_lease;
    if (!ask_bytes(t, b, formats, formats_capacity, formats_lease)) return abandon(t);
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_QueryCaps12, b, r) != ::av::TransportResult::ok) return false;
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (hresult != nullptr) *hresult = value; }
    { Caps12 value{};
      if (!r.read_pod(value)) return false;
      if (caps != nullptr) *caps = value; }
    if (!take_bytes(r, formats, formats_capacity, formats_lease, formats_size)) return false;
    return r.remaining() == 0u;
}

bool av_d3d12_QueryHeapSlices12(::av::ClientTransport& t, uint32_t* supported) {
    AV_SCOPE("av_d3d12_QueryHeapSlices12");
    ::av::WireWriter b = t.request_writer();
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_QueryHeapSlices12, b, r) != ::av::TransportResult::ok) return false;
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (supported != nullptr) *supported = value; }
    return r.remaining() == 0u;
}

bool av_d3d12_QueryHeapPlacement12(::av::ClientTransport& t, uint32_t* placed) {
    AV_SCOPE("av_d3d12_QueryHeapPlacement12");
    ::av::WireWriter b = t.request_writer();
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_QueryHeapPlacement12, b, r) != ::av::TransportResult::ok) return false;
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (placed != nullptr) *placed = value; }
    return r.remaining() == 0u;
}

bool av_d3d12_CreateHeap12(::av::ClientTransport& t, uint32_t heap, const HeapProperties& properties, uint32_t flags, uint64_t size, uint64_t alignment, uint64_t memory, uint64_t offset, uint32_t* hresult, uint64_t* placed) {
    AV_SCOPE("av_d3d12_CreateHeap12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(heap);
    b.write_pod(properties);
    b.write_pod<uint32_t>(flags);
    b.write_pod<uint64_t>(size);
    b.write_pod<uint64_t>(alignment);
    b.write_pod<uint64_t>(memory);
    b.write_pod<uint64_t>(offset);
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_CreateHeap12, b, r) != ::av::TransportResult::ok) return false;
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (hresult != nullptr) *hresult = value; }
    { uint64_t value{};
      if (!r.read_pod(value)) return false;
      if (placed != nullptr) *placed = value; }
    return r.remaining() == 0u;
}

bool av_d3d12_CreateCommittedResource12(::av::ClientTransport& t, uint32_t resource, const HeapProperties& properties, uint32_t heap_flags, const ResourceDesc& desc, uint32_t state, const ClearValue& clear, uint64_t address, uint32_t* hresult) {
    AV_SCOPE("av_d3d12_CreateCommittedResource12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(resource);
    b.write_pod(properties);
    b.write_pod<uint32_t>(heap_flags);
    b.write_pod(desc);
    b.write_pod<uint32_t>(state);
    b.write_pod(clear);
    b.write_pod<uint64_t>(address);
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_CreateCommittedResource12, b, r) != ::av::TransportResult::ok) return false;
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (hresult != nullptr) *hresult = value; }
    return r.remaining() == 0u;
}

bool av_d3d12_CreateHeapAsync12(::av::ClientTransport& t, uint32_t heap, const HeapProperties& properties, uint32_t flags, uint64_t size, uint64_t alignment, uint64_t memory, uint64_t offset) {
    AV_SCOPE("av_d3d12_CreateHeapAsync12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(heap);
    b.write_pod(properties);
    b.write_pod<uint32_t>(flags);
    b.write_pod<uint64_t>(size);
    b.write_pod<uint64_t>(alignment);
    b.write_pod<uint64_t>(memory);
    b.write_pod<uint64_t>(offset);
    return t.send_async(kCmd_CreateHeapAsync12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CreateCommittedResourceAsync12(::av::ClientTransport& t, uint32_t resource, const HeapProperties& properties, uint32_t heap_flags, const ResourceDesc& desc, uint32_t state, const ClearValue& clear, uint64_t address) {
    AV_SCOPE("av_d3d12_CreateCommittedResourceAsync12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(resource);
    b.write_pod(properties);
    b.write_pod<uint32_t>(heap_flags);
    b.write_pod(desc);
    b.write_pod<uint32_t>(state);
    b.write_pod(clear);
    b.write_pod<uint64_t>(address);
    return t.send_async(kCmd_CreateCommittedResourceAsync12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_ShareResource12(::av::ClientTransport& t, uint32_t resource, uint64_t key) {
    AV_SCOPE("av_d3d12_ShareResource12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(resource);
    b.write_pod<uint64_t>(key);
    return t.send_async(kCmd_ShareResource12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_ShareObject12(::av::ClientTransport& t, uint32_t object, uint64_t key) {
    AV_SCOPE("av_d3d12_ShareObject12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(object);
    b.write_pod<uint64_t>(key);
    return t.send_async(kCmd_ShareObject12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_Evict12(::av::ClientTransport& t, uint32_t object, uint32_t* done) {
    AV_SCOPE("av_d3d12_Evict12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(object);
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_Evict12, b, r) != ::av::TransportResult::ok) return false;
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (done != nullptr) *done = value; }
    return r.remaining() == 0u;
}

bool av_d3d12_MakeResident12(::av::ClientTransport& t, uint32_t object, uint32_t* hresult) {
    AV_SCOPE("av_d3d12_MakeResident12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(object);
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_MakeResident12, b, r) != ::av::TransportResult::ok) return false;
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (hresult != nullptr) *hresult = value; }
    return r.remaining() == 0u;
}

bool av_d3d12_OpenObject12(::av::ClientTransport& t, uint32_t object, uint64_t key, uint64_t address, uint32_t* kind, uint32_t* dimension, uint32_t* height, uint32_t* depth_or_array, uint32_t* mip_levels, uint32_t* format, uint32_t* sample_count, uint32_t* flags, uint64_t* width, uint64_t* size) {
    AV_SCOPE("av_d3d12_OpenObject12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(object);
    b.write_pod<uint64_t>(key);
    b.write_pod<uint64_t>(address);
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_OpenObject12, b, r) != ::av::TransportResult::ok) return false;
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (kind != nullptr) *kind = value; }
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (dimension != nullptr) *dimension = value; }
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (height != nullptr) *height = value; }
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (depth_or_array != nullptr) *depth_or_array = value; }
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (mip_levels != nullptr) *mip_levels = value; }
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (format != nullptr) *format = value; }
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (sample_count != nullptr) *sample_count = value; }
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (flags != nullptr) *flags = value; }
    { uint64_t value{};
      if (!r.read_pod(value)) return false;
      if (width != nullptr) *width = value; }
    { uint64_t value{};
      if (!r.read_pod(value)) return false;
      if (size != nullptr) *size = value; }
    return r.remaining() == 0u;
}

bool av_d3d12_AdoptLentImage12(::av::ClientTransport& t, uint32_t resource, uint64_t memory, const ResourceDesc& desc, uint32_t row_pitch, uint32_t* hresult) {
    AV_SCOPE("av_d3d12_AdoptLentImage12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(resource);
    b.write_pod<uint64_t>(memory);
    b.write_pod(desc);
    b.write_pod<uint32_t>(row_pitch);
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_AdoptLentImage12, b, r) != ::av::TransportResult::ok) return false;
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (hresult != nullptr) *hresult = value; }
    return r.remaining() == 0u;
}

bool av_d3d12_CreatePlacedResource12(::av::ClientTransport& t, uint32_t resource, uint32_t heap, uint64_t offset, const ResourceDesc& desc, uint32_t state, const ClearValue& clear, uint64_t address) {
    AV_SCOPE("av_d3d12_CreatePlacedResource12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(resource);
    b.write_pod<uint32_t>(heap);
    b.write_pod<uint64_t>(offset);
    b.write_pod(desc);
    b.write_pod<uint32_t>(state);
    b.write_pod(clear);
    b.write_pod<uint64_t>(address);
    return t.send_async(kCmd_CreatePlacedResource12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CreateReservedResource12(::av::ClientTransport& t, uint32_t resource, const ResourceDesc& desc, uint32_t state, const ClearValue& clear, uint64_t address) {
    AV_SCOPE("av_d3d12_CreateReservedResource12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(resource);
    b.write_pod(desc);
    b.write_pod<uint32_t>(state);
    b.write_pod(clear);
    b.write_pod<uint64_t>(address);
    return t.send_async(kCmd_CreateReservedResource12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_ResourceTiling12(::av::ClientTransport& t, uint32_t resource, uint32_t* tiles, uint32_t* packed_mips, uint32_t* packed_tiles) {
    AV_SCOPE("av_d3d12_ResourceTiling12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(resource);
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_ResourceTiling12, b, r) != ::av::TransportResult::ok) return false;
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (tiles != nullptr) *tiles = value; }
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (packed_mips != nullptr) *packed_mips = value; }
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (packed_tiles != nullptr) *packed_tiles = value; }
    return r.remaining() == 0u;
}

bool av_d3d12_ResourceAllocation12(::av::ClientTransport& t, const ResourceDesc& desc, uint64_t* size, uint64_t* alignment) {
    AV_SCOPE("av_d3d12_ResourceAllocation12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod(desc);
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_ResourceAllocation12, b, r) != ::av::TransportResult::ok) return false;
    { uint64_t value{};
      if (!r.read_pod(value)) return false;
      if (size != nullptr) *size = value; }
    { uint64_t value{};
      if (!r.read_pod(value)) return false;
      if (alignment != nullptr) *alignment = value; }
    return r.remaining() == 0u;
}

bool av_d3d12_CreateDescriptorHeap12(::av::ClientTransport& t, uint32_t heap, uint32_t type, uint32_t count, uint32_t flags) {
    AV_SCOPE("av_d3d12_CreateDescriptorHeap12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(heap);
    b.write_pod<uint32_t>(type);
    b.write_pod<uint32_t>(count);
    b.write_pod<uint32_t>(flags);
    return t.send_async(kCmd_CreateDescriptorHeap12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CreateShaderResourceView12(::av::ClientTransport& t, const DescriptorRef& at, uint32_t has_desc, const ViewDesc& desc) {
    AV_SCOPE("av_d3d12_CreateShaderResourceView12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod(at);
    b.write_pod<uint32_t>(has_desc);
    b.write_pod(desc);
    return t.send_async(kCmd_CreateShaderResourceView12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CreateUnorderedAccessView12(::av::ClientTransport& t, const DescriptorRef& at, uint32_t has_desc, const ViewDesc& desc) {
    AV_SCOPE("av_d3d12_CreateUnorderedAccessView12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod(at);
    b.write_pod<uint32_t>(has_desc);
    b.write_pod(desc);
    return t.send_async(kCmd_CreateUnorderedAccessView12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CreateRenderTargetView12(::av::ClientTransport& t, const DescriptorRef& at, uint32_t has_desc, const ViewDesc& desc) {
    AV_SCOPE("av_d3d12_CreateRenderTargetView12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod(at);
    b.write_pod<uint32_t>(has_desc);
    b.write_pod(desc);
    return t.send_async(kCmd_CreateRenderTargetView12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CreateDepthStencilView12(::av::ClientTransport& t, const DescriptorRef& at, uint32_t has_desc, const ViewDesc& desc) {
    AV_SCOPE("av_d3d12_CreateDepthStencilView12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod(at);
    b.write_pod<uint32_t>(has_desc);
    b.write_pod(desc);
    return t.send_async(kCmd_CreateDepthStencilView12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CreateConstantBufferView12(::av::ClientTransport& t, const DescriptorRef& at, uint64_t address, uint32_t size) {
    AV_SCOPE("av_d3d12_CreateConstantBufferView12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod(at);
    b.write_pod<uint64_t>(address);
    b.write_pod<uint32_t>(size);
    return t.send_async(kCmd_CreateConstantBufferView12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CreateSampler12(::av::ClientTransport& t, const DescriptorRef& at, const SamplerDesc& desc) {
    AV_SCOPE("av_d3d12_CreateSampler12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod(at);
    b.write_pod(desc);
    return t.send_async(kCmd_CreateSampler12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CopyDescriptors12(::av::ClientTransport& t, const DescriptorRef& destination, const DescriptorRef& source, uint32_t count) {
    AV_SCOPE("av_d3d12_CopyDescriptors12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod(destination);
    b.write_pod(source);
    b.write_pod<uint32_t>(count);
    return t.send_async(kCmd_CopyDescriptors12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CreateRootSignature12(::av::ClientTransport& t, uint32_t root, uint32_t flags, uint32_t parameter_count, const RootParameter* parameters, uint32_t range_count, const DescriptorRange* ranges, uint32_t sampler_count, const StaticSampler* samplers) {
    AV_SCOPE("av_d3d12_CreateRootSignature12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(root);
    b.write_pod<uint32_t>(flags);
    b.write_pod<uint32_t>(parameter_count);
    if (parameter_count > 64u || (parameter_count != 0u && parameters == nullptr)) return abandon(t);
    if (parameter_count != 0u) b.write(parameters, sizeof(*parameters) * parameter_count);
    b.write_pod<uint32_t>(range_count);
    if (range_count > 512u || (range_count != 0u && ranges == nullptr)) return abandon(t);
    if (range_count != 0u) b.write(ranges, sizeof(*ranges) * range_count);
    b.write_pod<uint32_t>(sampler_count);
    if (sampler_count > 64u || (sampler_count != 0u && samplers == nullptr)) return abandon(t);
    if (sampler_count != 0u) b.write(samplers, sizeof(*samplers) * sampler_count);
    return t.send_async(kCmd_CreateRootSignature12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CreateCommandSignature12(::av::ClientTransport& t, uint32_t signature, uint32_t root, uint32_t byte_stride, uint32_t argument_count, const IndirectArgument* arguments) {
    AV_SCOPE("av_d3d12_CreateCommandSignature12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(signature);
    b.write_pod<uint32_t>(root);
    b.write_pod<uint32_t>(byte_stride);
    b.write_pod<uint32_t>(argument_count);
    if (argument_count > 16u || (argument_count != 0u && arguments == nullptr)) return abandon(t);
    if (argument_count != 0u) b.write(arguments, sizeof(*arguments) * argument_count);
    return t.send_async(kCmd_CreateCommandSignature12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CreateGraphicsPipeline12(::av::ClientTransport& t, uint32_t pipeline, uint32_t root, const GraphicsState& state, uint32_t element_count, const InputElement* elements, uint32_t signature_count, const SignatureEntry* signatures, uint32_t stream_out_count, const StreamOutDeclaration* stream_out, uint32_t stride_count, const uint32_t* strides, uint32_t rasterized_stream, const void* vs, uint64_t vs_size, const void* hs, uint64_t hs_size, const void* ds, uint64_t ds_size, const void* gs, uint64_t gs_size, const void* ps, uint64_t ps_size, const void* ms, uint64_t ms_size, const void* as, uint64_t as_size, const void* cached, uint64_t cached_size) {
    AV_SCOPE("av_d3d12_CreateGraphicsPipeline12");
    const uint64_t blob_sizes[] = {vs_size > inline_bytes ? vs_size : 0u, hs_size > inline_bytes ? hs_size : 0u, ds_size > inline_bytes ? ds_size : 0u, gs_size > inline_bytes ? gs_size : 0u, ps_size > inline_bytes ? ps_size : 0u, ms_size > inline_bytes ? ms_size : 0u, as_size > inline_bytes ? as_size : 0u, cached_size > inline_bytes ? cached_size : 0u};
    ::av::WireWriter b = (blob_sizes[0] | blob_sizes[1] | blob_sizes[2] | blob_sizes[3] | blob_sizes[4] | blob_sizes[5] | blob_sizes[6] | blob_sizes[7]) != 0u ? t.request_writer_with_room(blob_sizes, 8u) : t.request_writer();
    b.write_pod<uint32_t>(pipeline);
    b.write_pod<uint32_t>(root);
    b.write_pod(state);
    b.write_pod<uint32_t>(element_count);
    if (element_count > 32u || (element_count != 0u && elements == nullptr)) return abandon(t);
    if (element_count != 0u) b.write(elements, sizeof(*elements) * element_count);
    b.write_pod<uint32_t>(signature_count);
    if (signature_count > 1024u || (signature_count != 0u && signatures == nullptr)) return abandon(t);
    if (signature_count != 0u) b.write(signatures, sizeof(*signatures) * signature_count);
    b.write_pod<uint32_t>(stream_out_count);
    if (stream_out_count > 128u || (stream_out_count != 0u && stream_out == nullptr)) return abandon(t);
    if (stream_out_count != 0u) b.write(stream_out, sizeof(*stream_out) * stream_out_count);
    b.write_pod<uint32_t>(stride_count);
    if (stride_count > 4u || (stride_count != 0u && strides == nullptr)) return abandon(t);
    if (stride_count != 0u) b.write(strides, sizeof(*strides) * stride_count);
    b.write_pod<uint32_t>(rasterized_stream);
    if (!put_bytes(t, b, vs, vs_size)) return abandon(t);
    if (!put_bytes(t, b, hs, hs_size)) return abandon(t);
    if (!put_bytes(t, b, ds, ds_size)) return abandon(t);
    if (!put_bytes(t, b, gs, gs_size)) return abandon(t);
    if (!put_bytes(t, b, ps, ps_size)) return abandon(t);
    if (!put_bytes(t, b, ms, ms_size)) return abandon(t);
    if (!put_bytes(t, b, as, as_size)) return abandon(t);
    if (!put_bytes(t, b, cached, cached_size)) return abandon(t);
    return t.send_async(kCmd_CreateGraphicsPipeline12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CreateComputePipeline12(::av::ClientTransport& t, uint32_t pipeline, uint32_t root, const void* cs, uint64_t cs_size, const void* cached, uint64_t cached_size) {
    AV_SCOPE("av_d3d12_CreateComputePipeline12");
    const uint64_t blob_sizes[] = {cs_size > inline_bytes ? cs_size : 0u, cached_size > inline_bytes ? cached_size : 0u};
    ::av::WireWriter b = (blob_sizes[0] | blob_sizes[1]) != 0u ? t.request_writer_with_room(blob_sizes, 2u) : t.request_writer();
    b.write_pod<uint32_t>(pipeline);
    b.write_pod<uint32_t>(root);
    if (!put_bytes(t, b, cs, cs_size)) return abandon(t);
    if (!put_bytes(t, b, cached, cached_size)) return abandon(t);
    return t.send_async(kCmd_CreateComputePipeline12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_PipelineBlob12(::av::ClientTransport& t, uint32_t pipeline, uint32_t* hresult, void* blob, uint64_t blob_capacity, uint64_t* blob_size) {
    AV_SCOPE("av_d3d12_PipelineBlob12");
    const uint64_t blob_sizes[] = {blob_capacity > inline_reply_bytes ? blob_capacity : 0u};
    ::av::WireWriter b = (blob_sizes[0]) != 0u ? t.request_writer_with_room(blob_sizes, 1u) : t.request_writer();
    b.write_pod<uint32_t>(pipeline);
    ::av::ClientBlobLease blob_lease;
    if (!ask_bytes(t, b, blob, blob_capacity, blob_lease)) return abandon(t);
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_PipelineBlob12, b, r) != ::av::TransportResult::ok) return false;
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (hresult != nullptr) *hresult = value; }
    if (!take_bytes(r, blob, blob_capacity, blob_lease, blob_size)) return false;
    return r.remaining() == 0u;
}

bool av_d3d12_CreateCommandQueue12(::av::ClientTransport& t, uint32_t queue, uint32_t type, uint32_t priority, uint32_t flags) {
    AV_SCOPE("av_d3d12_CreateCommandQueue12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(queue);
    b.write_pod<uint32_t>(type);
    b.write_pod<uint32_t>(priority);
    b.write_pod<uint32_t>(flags);
    return t.send_async(kCmd_CreateCommandQueue12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CreateCommandAllocator12(::av::ClientTransport& t, uint32_t allocator, uint32_t type) {
    AV_SCOPE("av_d3d12_CreateCommandAllocator12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(allocator);
    b.write_pod<uint32_t>(type);
    return t.send_async(kCmd_CreateCommandAllocator12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_ResetCommandAllocator12(::av::ClientTransport& t, uint32_t allocator) {
    AV_SCOPE("av_d3d12_ResetCommandAllocator12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(allocator);
    return t.send_async(kCmd_ResetCommandAllocator12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CreateCommandList12(::av::ClientTransport& t, uint32_t list, uint32_t allocator, uint32_t type, uint32_t pipeline) {
    AV_SCOPE("av_d3d12_CreateCommandList12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(allocator);
    b.write_pod<uint32_t>(type);
    b.write_pod<uint32_t>(pipeline);
    return t.send_async(kCmd_CreateCommandList12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_ResetCommandList12(::av::ClientTransport& t, uint32_t list, uint32_t allocator, uint32_t pipeline) {
    AV_SCOPE("av_d3d12_ResetCommandList12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(allocator);
    b.write_pod<uint32_t>(pipeline);
    return t.send_async(kCmd_ResetCommandList12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CloseCommandList12(::av::ClientTransport& t, uint32_t list) {
    AV_SCOPE("av_d3d12_CloseCommandList12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    return t.send_async(kCmd_CloseCommandList12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_ExecuteCommandLists12(::av::ClientTransport& t, uint32_t queue, uint32_t count, const uint32_t* lists) {
    AV_SCOPE("av_d3d12_ExecuteCommandLists12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(queue);
    b.write_pod<uint32_t>(count);
    if (count > 64u || (count != 0u && lists == nullptr)) return abandon(t);
    if (count != 0u) b.write(lists, sizeof(*lists) * count);
    return t.send_async(kCmd_ExecuteCommandLists12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_PresentResource12(::av::ClientTransport& t, uint32_t queue, uint32_t resource, uint32_t point) {
    AV_SCOPE("av_d3d12_PresentResource12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(queue);
    b.write_pod<uint32_t>(resource);
    b.write_pod<uint32_t>(point);
    return t.send_async(kCmd_PresentResource12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_UpdateTileMappings12(::av::ClientTransport& t, uint32_t queue, uint32_t resource, uint32_t region_count, const TileRegion* regions, uint32_t heap, uint32_t range_count, const TileRange* ranges, uint32_t flags) {
    AV_SCOPE("av_d3d12_UpdateTileMappings12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(queue);
    b.write_pod<uint32_t>(resource);
    b.write_pod<uint32_t>(region_count);
    if (region_count > 2048u || (region_count != 0u && regions == nullptr)) return abandon(t);
    if (region_count != 0u) b.write(regions, sizeof(*regions) * region_count);
    b.write_pod<uint32_t>(heap);
    b.write_pod<uint32_t>(range_count);
    if (range_count > 2048u || (range_count != 0u && ranges == nullptr)) return abandon(t);
    if (range_count != 0u) b.write(ranges, sizeof(*ranges) * range_count);
    b.write_pod<uint32_t>(flags);
    return t.send_async(kCmd_UpdateTileMappings12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CopyTileMappings12(::av::ClientTransport& t, uint32_t queue, uint32_t destination, const TileCoordinate& destination_start, uint32_t source, const TileCoordinate& source_start, const TileSize& size, uint32_t flags) {
    AV_SCOPE("av_d3d12_CopyTileMappings12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(queue);
    b.write_pod<uint32_t>(destination);
    b.write_pod(destination_start);
    b.write_pod<uint32_t>(source);
    b.write_pod(source_start);
    b.write_pod(size);
    b.write_pod<uint32_t>(flags);
    return t.send_async(kCmd_CopyTileMappings12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CreateQueryHeap12(::av::ClientTransport& t, uint32_t heap, uint32_t type, uint32_t count) {
    AV_SCOPE("av_d3d12_CreateQueryHeap12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(heap);
    b.write_pod<uint32_t>(type);
    b.write_pod<uint32_t>(count);
    return t.send_async(kCmd_CreateQueryHeap12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_ResourceBarrier12(::av::ClientTransport& t, uint32_t list, uint32_t count, const Barrier* barriers) {
    AV_SCOPE("av_d3d12_ResourceBarrier12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(count);
    if (count > 128u || (count != 0u && barriers == nullptr)) return abandon(t);
    if (count != 0u) b.write(barriers, sizeof(*barriers) * count);
    return t.send_async(kCmd_ResourceBarrier12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetPipelineState12(::av::ClientTransport& t, uint32_t list, uint32_t pipeline) {
    AV_SCOPE("av_d3d12_SetPipelineState12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(pipeline);
    return t.send_async(kCmd_SetPipelineState12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetRootSignature12(::av::ClientTransport& t, uint32_t list, uint32_t compute, uint32_t root) {
    AV_SCOPE("av_d3d12_SetRootSignature12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(compute);
    b.write_pod<uint32_t>(root);
    return t.send_async(kCmd_SetRootSignature12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetDescriptorHeaps12(::av::ClientTransport& t, uint32_t list, uint32_t count, const uint32_t* heaps) {
    AV_SCOPE("av_d3d12_SetDescriptorHeaps12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(count);
    if (count > 2u || (count != 0u && heaps == nullptr)) return abandon(t);
    if (count != 0u) b.write(heaps, sizeof(*heaps) * count);
    return t.send_async(kCmd_SetDescriptorHeaps12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetRootDescriptorTable12(::av::ClientTransport& t, uint32_t list, uint32_t compute, uint32_t parameter, const DescriptorRef& base) {
    AV_SCOPE("av_d3d12_SetRootDescriptorTable12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(compute);
    b.write_pod<uint32_t>(parameter);
    b.write_pod(base);
    return t.send_async(kCmd_SetRootDescriptorTable12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetRootConstants12(::av::ClientTransport& t, uint32_t list, uint32_t compute, uint32_t parameter, uint32_t first, uint32_t count, const uint32_t* values) {
    AV_SCOPE("av_d3d12_SetRootConstants12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(compute);
    b.write_pod<uint32_t>(parameter);
    b.write_pod<uint32_t>(first);
    b.write_pod<uint32_t>(count);
    if (count > 64u || (count != 0u && values == nullptr)) return abandon(t);
    if (count != 0u) b.write(values, sizeof(*values) * count);
    return t.send_async(kCmd_SetRootConstants12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetRootView12(::av::ClientTransport& t, uint32_t list, uint32_t compute, uint32_t parameter, uint32_t kind, uint64_t address) {
    AV_SCOPE("av_d3d12_SetRootView12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(compute);
    b.write_pod<uint32_t>(parameter);
    b.write_pod<uint32_t>(kind);
    b.write_pod<uint64_t>(address);
    return t.send_async(kCmd_SetRootView12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetTopology12(::av::ClientTransport& t, uint32_t list, uint32_t topology) {
    AV_SCOPE("av_d3d12_SetTopology12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(topology);
    return t.send_async(kCmd_SetTopology12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetVertexBuffers12(::av::ClientTransport& t, uint32_t list, uint32_t start, uint32_t count, const VertexBufferView* views) {
    AV_SCOPE("av_d3d12_SetVertexBuffers12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(start);
    b.write_pod<uint32_t>(count);
    if (start > 32u || count > 32u - start || (count != 0u && views == nullptr)) return abandon(t);
    if (count != 0u) b.write(views, sizeof(*views) * count);
    return t.send_async(kCmd_SetVertexBuffers12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetIndexBuffer12(::av::ClientTransport& t, uint32_t list, uint64_t address, uint32_t size, uint32_t format) {
    AV_SCOPE("av_d3d12_SetIndexBuffer12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint64_t>(address);
    b.write_pod<uint32_t>(size);
    b.write_pod<uint32_t>(format);
    return t.send_async(kCmd_SetIndexBuffer12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetViewports12(::av::ClientTransport& t, uint32_t list, uint32_t count, const Viewport* viewports) {
    AV_SCOPE("av_d3d12_SetViewports12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(count);
    if (count > 16u || (count != 0u && viewports == nullptr)) return abandon(t);
    if (count != 0u) b.write(viewports, sizeof(*viewports) * count);
    return t.send_async(kCmd_SetViewports12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetScissorRects12(::av::ClientTransport& t, uint32_t list, uint32_t count, const Rect* rects) {
    AV_SCOPE("av_d3d12_SetScissorRects12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(count);
    if (count > 16u || (count != 0u && rects == nullptr)) return abandon(t);
    if (count != 0u) b.write(rects, sizeof(*rects) * count);
    return t.send_async(kCmd_SetScissorRects12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetRenderTargets12(::av::ClientTransport& t, uint32_t list, uint32_t count, const DescriptorRef* targets, uint32_t has_depth, const DescriptorRef& depth) {
    AV_SCOPE("av_d3d12_SetRenderTargets12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(count);
    if (count > 8u || (count != 0u && targets == nullptr)) return abandon(t);
    if (count != 0u) b.write(targets, sizeof(*targets) * count);
    b.write_pod<uint32_t>(has_depth);
    b.write_pod(depth);
    return t.send_async(kCmd_SetRenderTargets12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetBlendFactor12(::av::ClientTransport& t, uint32_t list, const Float4& factor) {
    AV_SCOPE("av_d3d12_SetBlendFactor12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod(factor);
    return t.send_async(kCmd_SetBlendFactor12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetStencilRef12(::av::ClientTransport& t, uint32_t list, uint32_t reference) {
    AV_SCOPE("av_d3d12_SetStencilRef12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(reference);
    return t.send_async(kCmd_SetStencilRef12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_ClearRenderTargetView12(::av::ClientTransport& t, uint32_t list, const DescriptorRef& view, const Float4& color, uint32_t rect_count, const Rect* rects) {
    AV_SCOPE("av_d3d12_ClearRenderTargetView12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod(view);
    b.write_pod(color);
    b.write_pod<uint32_t>(rect_count);
    if (rect_count > 16u || (rect_count != 0u && rects == nullptr)) return abandon(t);
    if (rect_count != 0u) b.write(rects, sizeof(*rects) * rect_count);
    return t.send_async(kCmd_ClearRenderTargetView12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_ClearDepthStencilView12(::av::ClientTransport& t, uint32_t list, const DescriptorRef& view, uint32_t flags, float depth, uint32_t stencil, uint32_t rect_count, const Rect* rects) {
    AV_SCOPE("av_d3d12_ClearDepthStencilView12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod(view);
    b.write_pod<uint32_t>(flags);
    b.write_pod<float>(depth);
    b.write_pod<uint32_t>(stencil);
    b.write_pod<uint32_t>(rect_count);
    if (rect_count > 16u || (rect_count != 0u && rects == nullptr)) return abandon(t);
    if (rect_count != 0u) b.write(rects, sizeof(*rects) * rect_count);
    return t.send_async(kCmd_ClearDepthStencilView12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_DrawInstanced12(::av::ClientTransport& t, uint32_t list, uint32_t vertex_count, uint32_t instance_count, uint32_t start_vertex, uint32_t start_instance) {
    AV_SCOPE("av_d3d12_DrawInstanced12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(vertex_count);
    b.write_pod<uint32_t>(instance_count);
    b.write_pod<uint32_t>(start_vertex);
    b.write_pod<uint32_t>(start_instance);
    return t.send_async(kCmd_DrawInstanced12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_DrawIndexedInstanced12(::av::ClientTransport& t, uint32_t list, uint32_t index_count, uint32_t instance_count, uint32_t start_index, int32_t base_vertex, uint32_t start_instance) {
    AV_SCOPE("av_d3d12_DrawIndexedInstanced12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(index_count);
    b.write_pod<uint32_t>(instance_count);
    b.write_pod<uint32_t>(start_index);
    b.write_pod<int32_t>(base_vertex);
    b.write_pod<uint32_t>(start_instance);
    return t.send_async(kCmd_DrawIndexedInstanced12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_Dispatch12(::av::ClientTransport& t, uint32_t list, uint32_t x, uint32_t y, uint32_t z) {
    AV_SCOPE("av_d3d12_Dispatch12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(x);
    b.write_pod<uint32_t>(y);
    b.write_pod<uint32_t>(z);
    return t.send_async(kCmd_Dispatch12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_DispatchMesh12(::av::ClientTransport& t, uint32_t list, uint32_t x, uint32_t y, uint32_t z) {
    AV_SCOPE("av_d3d12_DispatchMesh12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(x);
    b.write_pod<uint32_t>(y);
    b.write_pod<uint32_t>(z);
    return t.send_async(kCmd_DispatchMesh12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetShadingRate12(::av::ClientTransport& t, uint32_t list, uint32_t base_rate, uint32_t combiner0, uint32_t combiner1) {
    AV_SCOPE("av_d3d12_SetShadingRate12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(base_rate);
    b.write_pod<uint32_t>(combiner0);
    b.write_pod<uint32_t>(combiner1);
    return t.send_async(kCmd_SetShadingRate12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetShadingRateImage12(::av::ClientTransport& t, uint32_t list, uint32_t image) {
    AV_SCOPE("av_d3d12_SetShadingRateImage12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(image);
    return t.send_async(kCmd_SetShadingRateImage12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_Barrier12(::av::ClientTransport& t, uint32_t list, uint32_t count, const LayoutBarrier* barriers) {
    AV_SCOPE("av_d3d12_Barrier12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(count);
    if (count > 128u || (count != 0u && barriers == nullptr)) return abandon(t);
    if (count != 0u) b.write(barriers, sizeof(*barriers) * count);
    return t.send_async(kCmd_Barrier12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CopyBufferRegion12(::av::ClientTransport& t, uint32_t list, uint32_t destination, uint64_t destination_offset, uint32_t source, uint64_t source_offset, uint64_t bytes) {
    AV_SCOPE("av_d3d12_CopyBufferRegion12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(destination);
    b.write_pod<uint64_t>(destination_offset);
    b.write_pod<uint32_t>(source);
    b.write_pod<uint64_t>(source_offset);
    b.write_pod<uint64_t>(bytes);
    return t.send_async(kCmd_CopyBufferRegion12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CopyTextureRegion12(::av::ClientTransport& t, uint32_t list, const CopyLocation& destination, uint32_t x, uint32_t y, uint32_t z, const CopyLocation& source, uint32_t has_box, const Box& box) {
    AV_SCOPE("av_d3d12_CopyTextureRegion12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod(destination);
    b.write_pod<uint32_t>(x);
    b.write_pod<uint32_t>(y);
    b.write_pod<uint32_t>(z);
    b.write_pod(source);
    b.write_pod<uint32_t>(has_box);
    b.write_pod(box);
    return t.send_async(kCmd_CopyTextureRegion12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CopyResource12(::av::ClientTransport& t, uint32_t list, uint32_t destination, uint32_t source) {
    AV_SCOPE("av_d3d12_CopyResource12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(destination);
    b.write_pod<uint32_t>(source);
    return t.send_async(kCmd_CopyResource12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_ResolveSubresource12(::av::ClientTransport& t, uint32_t list, uint32_t destination, uint32_t destination_subresource, uint32_t source, uint32_t source_subresource, uint32_t format) {
    AV_SCOPE("av_d3d12_ResolveSubresource12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(destination);
    b.write_pod<uint32_t>(destination_subresource);
    b.write_pod<uint32_t>(source);
    b.write_pod<uint32_t>(source_subresource);
    b.write_pod<uint32_t>(format);
    return t.send_async(kCmd_ResolveSubresource12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_BeginQuery12(::av::ClientTransport& t, uint32_t list, uint32_t heap, uint32_t type, uint32_t index) {
    AV_SCOPE("av_d3d12_BeginQuery12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(heap);
    b.write_pod<uint32_t>(type);
    b.write_pod<uint32_t>(index);
    return t.send_async(kCmd_BeginQuery12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_EndQuery12(::av::ClientTransport& t, uint32_t list, uint32_t heap, uint32_t type, uint32_t index) {
    AV_SCOPE("av_d3d12_EndQuery12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(heap);
    b.write_pod<uint32_t>(type);
    b.write_pod<uint32_t>(index);
    return t.send_async(kCmd_EndQuery12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_ResolveQueryData12(::av::ClientTransport& t, uint32_t list, uint32_t heap, uint32_t type, uint32_t first, uint32_t count, uint32_t destination, uint64_t offset) {
    AV_SCOPE("av_d3d12_ResolveQueryData12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(heap);
    b.write_pod<uint32_t>(type);
    b.write_pod<uint32_t>(first);
    b.write_pod<uint32_t>(count);
    b.write_pod<uint32_t>(destination);
    b.write_pod<uint64_t>(offset);
    return t.send_async(kCmd_ResolveQueryData12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_BeginEvent12(::av::ClientTransport& t, uint32_t list, uint32_t metadata, const void* data, uint64_t data_size) {
    AV_SCOPE("av_d3d12_BeginEvent12");
    const uint64_t blob_sizes[] = {data_size > inline_bytes ? data_size : 0u};
    ::av::WireWriter b = (blob_sizes[0]) != 0u ? t.request_writer_with_room(blob_sizes, 1u) : t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(metadata);
    if (!put_bytes(t, b, data, data_size)) return abandon(t);
    return t.send_async(kCmd_BeginEvent12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_EndEvent12(::av::ClientTransport& t, uint32_t list) {
    AV_SCOPE("av_d3d12_EndEvent12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    return t.send_async(kCmd_EndEvent12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetMarker12(::av::ClientTransport& t, uint32_t list, uint32_t metadata, const void* data, uint64_t data_size) {
    AV_SCOPE("av_d3d12_SetMarker12");
    const uint64_t blob_sizes[] = {data_size > inline_bytes ? data_size : 0u};
    ::av::WireWriter b = (blob_sizes[0]) != 0u ? t.request_writer_with_room(blob_sizes, 1u) : t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(metadata);
    if (!put_bytes(t, b, data, data_size)) return abandon(t);
    return t.send_async(kCmd_SetMarker12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_ExecuteIndirect12(::av::ClientTransport& t, uint32_t list, uint32_t signature, uint32_t max_count, uint32_t argument_buffer, uint64_t argument_offset, uint32_t count_buffer, uint64_t count_offset) {
    AV_SCOPE("av_d3d12_ExecuteIndirect12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(signature);
    b.write_pod<uint32_t>(max_count);
    b.write_pod<uint32_t>(argument_buffer);
    b.write_pod<uint64_t>(argument_offset);
    b.write_pod<uint32_t>(count_buffer);
    b.write_pod<uint64_t>(count_offset);
    return t.send_async(kCmd_ExecuteIndirect12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CopyTiles12(::av::ClientTransport& t, uint32_t list, uint32_t resource, const TileCoordinate& start, const TileSize& size, uint32_t buffer, uint64_t buffer_offset, uint32_t flags) {
    AV_SCOPE("av_d3d12_CopyTiles12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(resource);
    b.write_pod(start);
    b.write_pod(size);
    b.write_pod<uint32_t>(buffer);
    b.write_pod<uint64_t>(buffer_offset);
    b.write_pod<uint32_t>(flags);
    return t.send_async(kCmd_CopyTiles12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_ResolveSubresourceRegion12(::av::ClientTransport& t, uint32_t list, uint32_t destination, uint32_t destination_subresource, uint32_t x, uint32_t y, uint32_t source, uint32_t source_subresource, uint32_t has_rect, const Rect& rect, uint32_t format, uint32_t mode) {
    AV_SCOPE("av_d3d12_ResolveSubresourceRegion12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(destination);
    b.write_pod<uint32_t>(destination_subresource);
    b.write_pod<uint32_t>(x);
    b.write_pod<uint32_t>(y);
    b.write_pod<uint32_t>(source);
    b.write_pod<uint32_t>(source_subresource);
    b.write_pod<uint32_t>(has_rect);
    b.write_pod(rect);
    b.write_pod<uint32_t>(format);
    b.write_pod<uint32_t>(mode);
    return t.send_async(kCmd_ResolveSubresourceRegion12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetSamplePositions12(::av::ClientTransport& t, uint32_t list, uint32_t samples, uint32_t pixels, uint32_t count, const SamplePosition* positions) {
    AV_SCOPE("av_d3d12_SetSamplePositions12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(samples);
    b.write_pod<uint32_t>(pixels);
    b.write_pod<uint32_t>(count);
    if (count > 64u || (count != 0u && positions == nullptr)) return abandon(t);
    if (count != 0u) b.write(positions, sizeof(*positions) * count);
    return t.send_async(kCmd_SetSamplePositions12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_WriteBufferImmediate12(::av::ClientTransport& t, uint32_t list, uint32_t count, const ImmediateWrite* writes) {
    AV_SCOPE("av_d3d12_WriteBufferImmediate12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(count);
    if (count > 64u || (count != 0u && writes == nullptr)) return abandon(t);
    if (count != 0u) b.write(writes, sizeof(*writes) * count);
    return t.send_async(kCmd_WriteBufferImmediate12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetViewInstanceMask12(::av::ClientTransport& t, uint32_t list, uint32_t mask) {
    AV_SCOPE("av_d3d12_SetViewInstanceMask12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(mask);
    return t.send_async(kCmd_SetViewInstanceMask12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_GetClockOrigin12(::av::ClientTransport& t, uint32_t queue, uint64_t* ticks, uint64_t* frequency) {
    AV_SCOPE("av_d3d12_GetClockOrigin12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(queue);
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_GetClockOrigin12, b, r) != ::av::TransportResult::ok) return false;
    { uint64_t value{};
      if (!r.read_pod(value)) return false;
      if (ticks != nullptr) *ticks = value; }
    { uint64_t value{};
      if (!r.read_pod(value)) return false;
      if (frequency != nullptr) *frequency = value; }
    return r.remaining() == 0u;
}

bool av_d3d12_SetDepthBounds12(::av::ClientTransport& t, uint32_t list, float minimum, float maximum) {
    AV_SCOPE("av_d3d12_SetDepthBounds12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<float>(minimum);
    b.write_pod<float>(maximum);
    return t.send_async(kCmd_SetDepthBounds12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetFrontAndBackStencilRef12(::av::ClientTransport& t, uint32_t list, uint32_t front, uint32_t back) {
    AV_SCOPE("av_d3d12_SetFrontAndBackStencilRef12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(front);
    b.write_pod<uint32_t>(back);
    return t.send_async(kCmd_SetFrontAndBackStencilRef12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetPredication12(::av::ClientTransport& t, uint32_t list, uint32_t buffer, uint64_t offset, uint32_t op) {
    AV_SCOPE("av_d3d12_SetPredication12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(buffer);
    b.write_pod<uint64_t>(offset);
    b.write_pod<uint32_t>(op);
    return t.send_async(kCmd_SetPredication12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetStreamOutputTargets12(::av::ClientTransport& t, uint32_t list, uint32_t start, uint32_t count, const StreamOutputView* views) {
    AV_SCOPE("av_d3d12_SetStreamOutputTargets12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(start);
    b.write_pod<uint32_t>(count);
    if (start > 4u || count > 4u - start || (count != 0u && views == nullptr)) return abandon(t);
    if (count != 0u) b.write(views, sizeof(*views) * count);
    return t.send_async(kCmd_SetStreamOutputTargets12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_ClearUnorderedAccessViewUint12(::av::ClientTransport& t, uint32_t list, const DescriptorRef& gpu_view, const DescriptorRef& cpu_view, uint32_t resource, const Uint4& values, uint32_t rect_count, const Rect* rects) {
    AV_SCOPE("av_d3d12_ClearUnorderedAccessViewUint12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod(gpu_view);
    b.write_pod(cpu_view);
    b.write_pod<uint32_t>(resource);
    b.write_pod(values);
    b.write_pod<uint32_t>(rect_count);
    if (rect_count > 16u || (rect_count != 0u && rects == nullptr)) return abandon(t);
    if (rect_count != 0u) b.write(rects, sizeof(*rects) * rect_count);
    return t.send_async(kCmd_ClearUnorderedAccessViewUint12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_ClearUnorderedAccessViewFloat12(::av::ClientTransport& t, uint32_t list, const DescriptorRef& gpu_view, const DescriptorRef& cpu_view, uint32_t resource, const Float4& values, uint32_t rect_count, const Rect* rects) {
    AV_SCOPE("av_d3d12_ClearUnorderedAccessViewFloat12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod(gpu_view);
    b.write_pod(cpu_view);
    b.write_pod<uint32_t>(resource);
    b.write_pod(values);
    b.write_pod<uint32_t>(rect_count);
    if (rect_count > 16u || (rect_count != 0u && rects == nullptr)) return abandon(t);
    if (rect_count != 0u) b.write(rects, sizeof(*rects) * rect_count);
    return t.send_async(kCmd_ClearUnorderedAccessViewFloat12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_ExecuteBundle12(::av::ClientTransport& t, uint32_t list, uint32_t bundle) {
    AV_SCOPE("av_d3d12_ExecuteBundle12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(bundle);
    return t.send_async(kCmd_ExecuteBundle12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CreateStateObject12(::av::ClientTransport& t, uint32_t object, uint32_t parent, uint32_t type, uint32_t subobject_count, const StateSubobject* subobjects, uint32_t export_count, const StateExport* exports, uint32_t association_count, const StateAssociation* associations, const void* names, uint64_t names_size, const void* libraries, uint64_t libraries_size, uint32_t* hresult) {
    AV_SCOPE("av_d3d12_CreateStateObject12");
    const uint64_t blob_sizes[] = {names_size > inline_bytes ? names_size : 0u, libraries_size > inline_bytes ? libraries_size : 0u};
    ::av::WireWriter b = (blob_sizes[0] | blob_sizes[1]) != 0u ? t.request_writer_with_room(blob_sizes, 2u) : t.request_writer();
    b.write_pod<uint32_t>(object);
    b.write_pod<uint32_t>(parent);
    b.write_pod<uint32_t>(type);
    b.write_pod<uint32_t>(subobject_count);
    if (subobject_count > 1024u || (subobject_count != 0u && subobjects == nullptr)) return abandon(t);
    if (subobject_count != 0u) b.write(subobjects, sizeof(*subobjects) * subobject_count);
    b.write_pod<uint32_t>(export_count);
    if (export_count > 16384u || (export_count != 0u && exports == nullptr)) return abandon(t);
    if (export_count != 0u) b.write(exports, sizeof(*exports) * export_count);
    b.write_pod<uint32_t>(association_count);
    if (association_count > 16384u || (association_count != 0u && associations == nullptr)) return abandon(t);
    if (association_count != 0u) b.write(associations, sizeof(*associations) * association_count);
    if (!put_bytes(t, b, names, names_size)) return abandon(t);
    if (!put_bytes(t, b, libraries, libraries_size)) return abandon(t);
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_CreateStateObject12, b, r) != ::av::TransportResult::ok) return false;
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (hresult != nullptr) *hresult = value; }
    return r.remaining() == 0u;
}

bool av_d3d12_StateObjectIdentifier12(::av::ClientTransport& t, uint32_t object, const void* name, uint64_t name_size, uint32_t* found, ShaderIdentifier* identifier) {
    AV_SCOPE("av_d3d12_StateObjectIdentifier12");
    const uint64_t blob_sizes[] = {name_size > inline_bytes ? name_size : 0u};
    ::av::WireWriter b = (blob_sizes[0]) != 0u ? t.request_writer_with_room(blob_sizes, 1u) : t.request_writer();
    b.write_pod<uint32_t>(object);
    if (!put_bytes(t, b, name, name_size)) return abandon(t);
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_StateObjectIdentifier12, b, r) != ::av::TransportResult::ok) return false;
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (found != nullptr) *found = value; }
    { ShaderIdentifier value{};
      if (!r.read_pod(value)) return false;
      if (identifier != nullptr) *identifier = value; }
    return r.remaining() == 0u;
}

bool av_d3d12_StateObjectStackSize12(::av::ClientTransport& t, uint32_t object, const void* name, uint64_t name_size, uint32_t* size) {
    AV_SCOPE("av_d3d12_StateObjectStackSize12");
    const uint64_t blob_sizes[] = {name_size > inline_bytes ? name_size : 0u};
    ::av::WireWriter b = (blob_sizes[0]) != 0u ? t.request_writer_with_room(blob_sizes, 1u) : t.request_writer();
    b.write_pod<uint32_t>(object);
    if (!put_bytes(t, b, name, name_size)) return abandon(t);
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_StateObjectStackSize12, b, r) != ::av::TransportResult::ok) return false;
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (size != nullptr) *size = value; }
    return r.remaining() == 0u;
}

bool av_d3d12_SetPipelineStackSize12(::av::ClientTransport& t, uint32_t object, uint32_t bytes) {
    AV_SCOPE("av_d3d12_SetPipelineStackSize12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(object);
    b.write_pod<uint32_t>(bytes);
    return t.send_async(kCmd_SetPipelineStackSize12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_AccelerationStructurePrebuild12(::av::ClientTransport& t, uint32_t type, uint32_t flags, uint32_t num_descs, uint32_t layout, uint32_t geometry_count, const RaytracingGeometry* geometries, uint32_t* hresult, uint64_t* result_bytes, uint64_t* scratch_bytes, uint64_t* update_scratch_bytes) {
    AV_SCOPE("av_d3d12_AccelerationStructurePrebuild12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(type);
    b.write_pod<uint32_t>(flags);
    b.write_pod<uint32_t>(num_descs);
    b.write_pod<uint32_t>(layout);
    b.write_pod<uint32_t>(geometry_count);
    if (geometry_count > 8192u || (geometry_count != 0u && geometries == nullptr)) return abandon(t);
    if (geometry_count != 0u) b.write(geometries, sizeof(*geometries) * geometry_count);
    const ::av::SyncCallScope call{t};
    ::av::WireReader r{nullptr, 0u};
    if (t.send_sync(kCmd_AccelerationStructurePrebuild12, b, r) != ::av::TransportResult::ok) return false;
    { uint32_t value{};
      if (!r.read_pod(value)) return false;
      if (hresult != nullptr) *hresult = value; }
    { uint64_t value{};
      if (!r.read_pod(value)) return false;
      if (result_bytes != nullptr) *result_bytes = value; }
    { uint64_t value{};
      if (!r.read_pod(value)) return false;
      if (scratch_bytes != nullptr) *scratch_bytes = value; }
    { uint64_t value{};
      if (!r.read_pod(value)) return false;
      if (update_scratch_bytes != nullptr) *update_scratch_bytes = value; }
    return r.remaining() == 0u;
}

bool av_d3d12_BuildAccelerationStructure12(::av::ClientTransport& t, uint32_t list, uint32_t type, uint32_t flags, uint32_t num_descs, uint32_t layout, uint64_t destination, uint64_t source, uint64_t scratch, uint64_t instances, uint32_t geometry_count, const RaytracingGeometry* geometries, uint32_t postbuild_count, const RaytracingPostbuild* postbuilds) {
    AV_SCOPE("av_d3d12_BuildAccelerationStructure12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(type);
    b.write_pod<uint32_t>(flags);
    b.write_pod<uint32_t>(num_descs);
    b.write_pod<uint32_t>(layout);
    b.write_pod<uint64_t>(destination);
    b.write_pod<uint64_t>(source);
    b.write_pod<uint64_t>(scratch);
    b.write_pod<uint64_t>(instances);
    b.write_pod<uint32_t>(geometry_count);
    if (geometry_count > 8192u || (geometry_count != 0u && geometries == nullptr)) return abandon(t);
    if (geometry_count != 0u) b.write(geometries, sizeof(*geometries) * geometry_count);
    b.write_pod<uint32_t>(postbuild_count);
    if (postbuild_count > 8u || (postbuild_count != 0u && postbuilds == nullptr)) return abandon(t);
    if (postbuild_count != 0u) b.write(postbuilds, sizeof(*postbuilds) * postbuild_count);
    return t.send_async(kCmd_BuildAccelerationStructure12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_EmitAccelerationStructurePostbuild12(::av::ClientTransport& t, uint32_t list, uint32_t type, uint64_t destination, uint32_t source_count, const uint64_t* sources) {
    AV_SCOPE("av_d3d12_EmitAccelerationStructurePostbuild12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(type);
    b.write_pod<uint64_t>(destination);
    b.write_pod<uint32_t>(source_count);
    if (source_count > 4096u || (source_count != 0u && sources == nullptr)) return abandon(t);
    if (source_count != 0u) b.write(sources, sizeof(*sources) * source_count);
    return t.send_async(kCmd_EmitAccelerationStructurePostbuild12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_CopyAccelerationStructure12(::av::ClientTransport& t, uint32_t list, uint64_t destination, uint64_t source, uint32_t mode) {
    AV_SCOPE("av_d3d12_CopyAccelerationStructure12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint64_t>(destination);
    b.write_pod<uint64_t>(source);
    b.write_pod<uint32_t>(mode);
    return t.send_async(kCmd_CopyAccelerationStructure12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_SetStateObject12(::av::ClientTransport& t, uint32_t list, uint32_t object) {
    AV_SCOPE("av_d3d12_SetStateObject12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod<uint32_t>(object);
    return t.send_async(kCmd_SetStateObject12, b) == ::av::TransportResult::ok;
}

bool av_d3d12_DispatchRays12(::av::ClientTransport& t, uint32_t list, const RayTable& raygen, const RayTable& miss, const RayTable& hit, const RayTable& callable, uint32_t width, uint32_t height, uint32_t depth) {
    AV_SCOPE("av_d3d12_DispatchRays12");
    ::av::WireWriter b = t.request_writer();
    b.write_pod<uint32_t>(list);
    b.write_pod(raygen);
    b.write_pod(miss);
    b.write_pod(hit);
    b.write_pod(callable);
    b.write_pod<uint32_t>(width);
    b.write_pod<uint32_t>(height);
    b.write_pod<uint32_t>(depth);
    return t.send_async(kCmd_DispatchRays12, b) == ::av::TransportResult::ok;
}

}  // namespace av::d3d12proto
