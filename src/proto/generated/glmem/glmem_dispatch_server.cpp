// THIS FILE IS GENERATED. DO NOT EDIT.
// Regenerate with: python -m av_codegen.d3d --xml tools/codegen/registry/glmem.toml --out ...

#include "proto/generated/glmem/glmem_dispatch_server.h"

#include "core/trace/function_scope.hpp"
#include "proto/generated/glmem/glmem_protocol_ids.h"

namespace av::glmemproto {

namespace {

constexpr uint64_t inline_reply_bytes = 32768u;
constexpr uint8_t tag_inline = 0u;
constexpr uint8_t tag_blob = 1u;

bool read_bytes(ServerDispatch& s, ::av::WireReader& r, ::av::WireArena& arena, const uint8_t*& data,
                uint64_t& size) {
    uint8_t tag = 0u;
    if (!r.read_pod(size) || !r.read_pod(tag)) return false;
    data = nullptr;
    if (tag == tag_blob) {
        uint64_t offset = 0u;
        if (!r.read_pod(offset)) return false;
        data = s.guest_bytes(offset, size);
        return size == 0u || data != nullptr;
    }
    if (tag != tag_inline) return false;
    if (size == 0u) return true;
    if (size > r.remaining()) return false;
    uint8_t* copy = arena.allocate<uint8_t>(static_cast<size_t>(size));
    if (copy == nullptr) return false;
    if (!r.read(copy, static_cast<size_t>(size))) return false;
    data = copy;
    return true;
}

[[maybe_unused]] bool read_out_bytes(ServerDispatch& s, ::av::WireReader& r, ::av::WireArena& arena, uint8_t*& data,
                    uint64_t& capacity, bool& in_blob) {
    uint8_t tag = 0u;
    if (!r.read_pod(capacity) || !r.read_pod(tag)) return false;
    data = nullptr;
    in_blob = tag == tag_blob;
    if (in_blob) {
        uint64_t offset = 0u;
        if (!r.read_pod(offset)) return false;
        data = s.guest_bytes(offset, capacity);
        return capacity == 0u || data != nullptr;
    }
    if (tag != tag_inline || capacity > inline_reply_bytes) return false;
    if (capacity == 0u) return true;
    data = arena.allocate<uint8_t>(static_cast<size_t>(capacity));
    return data != nullptr;
}

[[maybe_unused]] void write_out_bytes(::av::WireWriter& reply, const uint8_t* data, uint64_t size, uint64_t capacity, bool in_blob) {
    const uint64_t answered = size < capacity ? size : capacity;
    reply.write_pod<uint64_t>(answered);
    if (!in_blob && answered != 0u) reply.write(data, static_cast<size_t>(answered));
}

}  // namespace

ServerDispatch::ServerDispatch(const ::av::GuestBytes& guest) : guest_(guest) {}

uint8_t* ServerDispatch::guest_bytes(uint64_t offset, uint64_t size) const {
    return guest_.at(offset, size);
}

static bool decode_QueryBufferSlicesGL(ServerDispatch& s, ::av::WireReader& r, ::av::WireWriter& reply, ::av::WireArena& arena) {
    AV_SCOPE("server:glmem:QueryBufferSlicesGL");
    (void)s;
    (void)reply;
    (void)arena;
    uint32_t supported{};
    if (r.remaining() != 0u) return false;
    if (!s.on_QueryBufferSlicesGL(supported)) return false;
    reply.write_pod(supported);
    return true;
}

static bool decode_PlaceBufferSlice(ServerDispatch& s, ::av::WireReader& r, ::av::WireWriter& reply, ::av::WireArena& arena) {
    AV_SCOPE("server:glmem:PlaceBufferSlice");
    (void)s;
    (void)reply;
    (void)arena;
    uint32_t buffer{};
    if (!r.read_pod(buffer)) return false;
    uint64_t memory{};
    if (!r.read_pod(memory)) return false;
    uint64_t offset{};
    if (!r.read_pod(offset)) return false;
    uint64_t bytes{};
    if (!r.read_pod(bytes)) return false;
    uint32_t flags{};
    if (!r.read_pod(flags)) return false;
    uint32_t placed{};
    if (r.remaining() != 0u) return false;
    if (!s.on_PlaceBufferSlice(buffer, memory, offset, bytes, flags, placed)) return false;
    reply.write_pod(placed);
    return true;
}

static bool decode_ForgetBufferSlice(ServerDispatch& s, ::av::WireReader& r, ::av::WireWriter& reply, ::av::WireArena& arena) {
    AV_SCOPE("server:glmem:ForgetBufferSlice");
    (void)s;
    (void)reply;
    (void)arena;
    uint32_t buffer{};
    if (!r.read_pod(buffer)) return false;
    if (r.remaining() != 0u) return false;
    if (!s.on_ForgetBufferSlice(buffer)) return false;
    return true;
}

static bool decode_WriteBuffer(ServerDispatch& s, ::av::WireReader& r, ::av::WireWriter& reply, ::av::WireArena& arena) {
    AV_SCOPE("server:glmem:WriteBuffer");
    (void)s;
    (void)reply;
    (void)arena;
    uint32_t buffer{};
    if (!r.read_pod(buffer)) return false;
    uint64_t offset{};
    if (!r.read_pod(offset)) return false;
    const uint8_t* data = nullptr;
    uint64_t data_size = 0u;
    if (!read_bytes(s, r, arena, data, data_size)) return false;
    if (r.remaining() != 0u) return false;
    if (!s.on_WriteBuffer(buffer, offset, data, data_size)) return false;
    return true;
}

static bool decode_MarkGlErrors(ServerDispatch& s, ::av::WireReader& r, ::av::WireWriter& reply, ::av::WireArena& arena) {
    AV_SCOPE("server:glmem:MarkGlErrors");
    (void)s;
    (void)reply;
    (void)arena;
    if (r.remaining() != 0u) return false;
    if (!s.on_MarkGlErrors()) return false;
    return true;
}

static bool decode_ErrorsSinceMark(ServerDispatch& s, ::av::WireReader& r, ::av::WireWriter& reply, ::av::WireArena& arena) {
    AV_SCOPE("server:glmem:ErrorsSinceMark");
    (void)s;
    (void)reply;
    (void)arena;
    uint32_t error{};
    if (r.remaining() != 0u) return false;
    if (!s.on_ErrorsSinceMark(error)) return false;
    reply.write_pod(error);
    return true;
}

static bool decode_BufferStorageState(ServerDispatch& s, ::av::WireReader& r, ::av::WireWriter& reply, ::av::WireArena& arena) {
    AV_SCOPE("server:glmem:BufferStorageState");
    (void)s;
    (void)reply;
    (void)arena;
    uint32_t buffer{};
    if (!r.read_pod(buffer)) return false;
    uint32_t state{};
    uint32_t flags{};
    uint64_t size{};
    uint32_t refused{};
    if (r.remaining() != 0u) return false;
    if (!s.on_BufferStorageState(buffer, state, flags, size, refused)) return false;
    reply.write_pod(state);
    reply.write_pod(flags);
    reply.write_pod(size);
    reply.write_pod(refused);
    return true;
}

static bool decode_PinBuffer(ServerDispatch& s, ::av::WireReader& r, ::av::WireWriter& reply, ::av::WireArena& arena) {
    AV_SCOPE("server:glmem:PinBuffer");
    (void)s;
    (void)reply;
    (void)arena;
    uint32_t buffer{};
    if (!r.read_pod(buffer)) return false;
    uint64_t memory{};
    if (!r.read_pod(memory)) return false;
    uint64_t offset{};
    if (!r.read_pod(offset)) return false;
    uint64_t bytes{};
    if (!r.read_pod(bytes)) return false;
    uint32_t usage{};
    if (!r.read_pod(usage)) return false;
    if (r.remaining() != 0u) return false;
    if (!s.on_PinBuffer(buffer, memory, offset, bytes, usage)) return false;
    return true;
}

static bool decode_StoreData(ServerDispatch& s, ::av::WireReader& r, ::av::WireWriter& reply, ::av::WireArena& arena) {
    AV_SCOPE("server:glmem:StoreData");
    (void)s;
    (void)reply;
    (void)arena;
    uint64_t offset{};
    if (!r.read_pod(offset)) return false;
    const uint8_t* data = nullptr;
    uint64_t data_size = 0u;
    if (!read_bytes(s, r, arena, data, data_size)) return false;
    if (r.remaining() != 0u) return false;
    if (!s.on_StoreData(offset, data, data_size)) return false;
    return true;
}

bool knows_command(uint32_t cmd_id) {
    switch (cmd_id) {
        case kCmd_QueryBufferSlicesGL:
        case kCmd_PlaceBufferSlice:
        case kCmd_ForgetBufferSlice:
        case kCmd_WriteBuffer:
        case kCmd_MarkGlErrors:
        case kCmd_ErrorsSinceMark:
        case kCmd_BufferStorageState:
        case kCmd_PinBuffer:
        case kCmd_StoreData:
            return true;
        default: return false;
    }
}

bool dispatch_command(ServerDispatch& s, uint32_t cmd_id, ::av::WireReader& r,
                      ::av::WireWriter& reply, ::av::WireArena& arena) {
    switch (cmd_id) {
        case kCmd_QueryBufferSlicesGL: return decode_QueryBufferSlicesGL(s, r, reply, arena);
        case kCmd_PlaceBufferSlice: return decode_PlaceBufferSlice(s, r, reply, arena);
        case kCmd_ForgetBufferSlice: return decode_ForgetBufferSlice(s, r, reply, arena);
        case kCmd_WriteBuffer: return decode_WriteBuffer(s, r, reply, arena);
        case kCmd_MarkGlErrors: return decode_MarkGlErrors(s, r, reply, arena);
        case kCmd_ErrorsSinceMark: return decode_ErrorsSinceMark(s, r, reply, arena);
        case kCmd_BufferStorageState: return decode_BufferStorageState(s, r, reply, arena);
        case kCmd_PinBuffer: return decode_PinBuffer(s, r, reply, arena);
        case kCmd_StoreData: return decode_StoreData(s, r, reply, arena);
        default: return false;
    }
}

}  // namespace av::glmemproto
