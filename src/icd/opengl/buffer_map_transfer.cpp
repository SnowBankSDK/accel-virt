#include "icd/opengl/buffer_map_transfer.hpp"

#include "core/platform/block_source.hpp"
#include "core/trace/function_scope.hpp"
#include "icd/common/pieces.hpp"
#include "icd/opengl/buffer_mapping.hpp"
#include "icd/opengl/buffer_shadows.hpp"
#include "proto/client/client_transport.hpp"
#include "proto/client/transfer_room.hpp"
#include "proto/generated/glmem/glmem_dispatch_client.h"

#include "gl_dispatch_client.h"

static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "change_end finds the first equal byte in the low end");

namespace av::glicd {

// A map is a guest copy of the buffer's range, and a write-back can only send bytes. What the client changed is
// what differs from the copy's seen bytes: what the client last saw of the range, set when the map is filled, by
// every byte the ICD itself sends into it and at every refresh. The buffer's shadow cannot say it, since every
// command the host runs into the buffer drops it while the map lives on (ARB_buffer_storage lets the server read
// and write a persistent map's range).
BufferMapTransfer::BufferMapTransfer(BlockSource &memory, BufferShadows &shadows)
    : memory_(memory), shadows_(shadows), scratch_{}
{
    AV_SCOPE("BufferMapTransfer::BufferMapTransfer");
}

Status BufferMapTransfer::start(ClientTransport &wire, BufferMapping &mapping)
{
    AV_SCOPE("BufferMapTransfer::start");
    const uint32_t access = mapping.access();
    const bool     reads = (access & BufferMapping::map_read) != 0u;
    const uint8_t *const known = reads ? nullptr : shadows_.covering(mapping.buffer(), mapping.offset(), mapping.bytes());
    const bool     from_host = reads || (known == nullptr && !starts_blank(mapping));
    if (known == nullptr && !from_host) return Status::ok;
    if (mapping.diffs() || (reads && mapping.persistent_writes())) {
        uint8_t *const seen = static_cast<uint8_t *>(memory_.allocate(static_cast<size_t>(mapping.bytes()), Pool::paged));
        if (seen == nullptr) return Status::no_memory;
        mapping.hold_seen(seen);
    }
    if (from_host) {
        read(wire, mapping);
        if ((access & (BufferMapping::map_write | BufferMapping::map_persistent)) == BufferMapping::map_write)
            shadows_.keep(mapping.buffer(), mapping.offset(), mapping.bytes(), mapping.at());
    } else {
        __builtin_memcpy(mapping.at(), known, static_cast<size_t>(mapping.bytes()));
    }
    if (mapping.seen() != nullptr) __builtin_memcpy(mapping.seen(), mapping.at(), static_cast<size_t>(mapping.bytes()));
    return Status::ok;
}

void BufferMapTransfer::flush(ClientTransport &wire, BufferMapping &mapping, uint64_t offset, uint64_t length)
{
    AV_SCOPE("BufferMapTransfer::flush");
    if (length == 0u) return;
    send(wire, mapping, offset, offset + length);
    sent(mapping, offset, offset + length);
}

// A map that starts blank is one the host never wrote into while it lives, so sending all of it is exact.
void BufferMapTransfer::write_back(ClientTransport &wire, BufferMapping &mapping)
{
    AV_SCOPE("BufferMapTransfer::write_back");
    if (!mapping.diffs()) return;
    if (mapping.seen() != nullptr) return send_changes(wire, mapping, host_may_have_written(mapping) ? 0u : merge_gap);
    send(wire, mapping, 0u, mapping.bytes());
    shadows_.keep(mapping.buffer(), mapping.offset(), mapping.bytes(), mapping.at());
}

// The client sees what the server wrote into a persistent map after the fence that follows the write completes
// (ARB_buffer_storage: at once for a coherent map, after a CLIENT_MAPPED_BUFFER_BARRIER_BIT barrier for any
// other). A map the client only writes is read too when the host may have written its range: its seen bytes must
// hold the host's, or a client write of the value it last wrote over a host write would look unchanged.
void BufferMapTransfer::refresh(ClientTransport &wire, BufferMapping &mapping)
{
    AV_SCOPE("BufferMapTransfer::refresh");
    const bool reads = (mapping.access() & BufferMapping::map_read) != 0u;
    if (!reads && !(mapping.diffs() && host_may_have_written(mapping))) return;
    write_back(wire, mapping);
    read_over(wire, mapping);
    mapping.refreshed();
}

void BufferMapTransfer::wrote(BufferMapping &mapping, uint64_t offset, uint64_t length, const uint8_t *bytes)
{
    AV_SCOPE("BufferMapTransfer::wrote");
    const uint64_t start = mapping.offset();
    const uint64_t end = start + mapping.bytes();
    const uint64_t before = offset < start ? start - offset : 0u;
    if (offset >= end || length <= before) return;
    const uint64_t from = offset + before;
    const uint64_t copied = length - before < end - from ? length - before : end - from;
    __builtin_memcpy(mapping.at() + (from - start), bytes + before, static_cast<size_t>(copied));
    if (mapping.seen() != nullptr)
        __builtin_memcpy(mapping.seen() + (from - start), bytes + before, static_cast<size_t>(copied));
}

void BufferMapTransfer::close(BufferMapping &mapping)
{
    AV_SCOPE("BufferMapTransfer::close");
    if (mapping.seen() != nullptr) memory_.release(mapping.seen());
    mapping.hold_seen(nullptr);
}

// A persistent map whose write-backs compare against its seen bytes must start from the host's bytes: a blank
// start would make every byte the client leaves alone look like one the host already holds.
bool BufferMapTransfer::starts_blank(const BufferMapping &mapping) const
{
    AV_SCOPE("BufferMapTransfer::starts_blank");
    if (mapping.persistent_writes() && mapping.diffs()) return false;
    const uint32_t keeps_nothing =
        BufferMapping::map_invalidate_range | BufferMapping::map_invalidate_buffer | BufferMapping::map_flush_explicit;
    return (mapping.access() & keeps_nothing) != 0u || shadows_.fresh(mapping.buffer());
}

bool BufferMapTransfer::host_may_have_written(const BufferMapping &mapping) const
{
    AV_SCOPE("BufferMapTransfer::host_may_have_written");
    return mapping.stale() || !shadows_.trusted();
}

void BufferMapTransfer::read(ClientTransport &wire, const BufferMapping &mapping)
{
    AV_SCOPE("BufferMapTransfer::read");
    icd::Pieces pieces(mapping.bytes(), wire.room().inline_read(), wire);
    while (pieces.next())
        glproto::av_glGetNamedBufferSubData(wire, mapping.buffer(),
                                             static_cast<GLintptr>(mapping.offset() + pieces.offset()),
                                             static_cast<GLsizeiptr>(pieces.count()), mapping.at() + pieces.offset());
}

// A byte the client changed and has not sent yet stays: the next write-back sends it over what the host holds.
void BufferMapTransfer::read_over(ClientTransport &wire, BufferMapping &mapping)
{
    AV_SCOPE("BufferMapTransfer::read_over");
    if (mapping.seen() == nullptr) return read(wire, mapping);
    const uint64_t room = wire.room().inline_read();
    icd::Pieces    pieces(mapping.bytes(), room < scratch_bytes ? room : scratch_bytes, wire);
    while (pieces.next()) {
        glproto::av_glGetNamedBufferSubData(wire, mapping.buffer(),
                                             static_cast<GLintptr>(mapping.offset() + pieces.offset()),
                                             static_cast<GLsizeiptr>(pieces.count()), scratch_);
        merge(mapping.at() + pieces.offset(), mapping.seen() + pieces.offset(), pieces.count());
    }
}

void BufferMapTransfer::merge(uint8_t *view, uint8_t *seen, uint64_t count) const
{
    AV_SCOPE("BufferMapTransfer::merge");
    for (uint64_t at = 0u; at < count; at++) {
        view[at] = view[at] == seen[at] ? scratch_[at] : view[at];
        seen[at] = scratch_[at];
    }
}

void BufferMapTransfer::send(ClientTransport &wire, const BufferMapping &mapping, uint64_t at, uint64_t end)
{
    AV_SCOPE("BufferMapTransfer::send");
    icd::SplitReport split(wire);
    while (at < end) {
        split.piece();
        const size_t chunk = wire.room().write_piece(wire, end - at);
        static_cast<void>(glmemproto::av_glmem_WriteBuffer(wire, mapping.buffer(), mapping.offset() + at,
                                                           mapping.at() + at, chunk));
        at += chunk;
    }
}

void BufferMapTransfer::sent(BufferMapping &mapping, uint64_t at, uint64_t end)
{
    AV_SCOPE("BufferMapTransfer::sent");
    if (mapping.seen() != nullptr)
        __builtin_memcpy(mapping.seen() + at, mapping.at() + at, static_cast<size_t>(end - at));
    shadows_.wrote(mapping.buffer(), mapping.offset() + at, end - at, mapping.at() + at);
}

// Unchanged bytes between two changes go along only while the host cannot have written them: they then equal what
// the host holds, and one write costs less than two.
void BufferMapTransfer::send_changes(ClientTransport &wire, BufferMapping &mapping, uint64_t gap)
{
    AV_SCOPE("BufferMapTransfer::send_changes");
    const uint64_t length = mapping.bytes();
    uint64_t       start = next_change(mapping, 0u);
    while (start < length) {
        uint64_t end = change_end(mapping, start);
        uint64_t next = next_change(mapping, end);
        while (next < length && next - end < gap) {
            end = change_end(mapping, next);
            next = next_change(mapping, end);
        }
        send(wire, mapping, start, end);
        sent(mapping, start, end);
        start = next;
    }
}

uint64_t BufferMapTransfer::next_change(const BufferMapping &mapping, uint64_t at) const
{
    AV_SCOPE("BufferMapTransfer::next_change");
    const uint8_t *const view = mapping.at();
    const uint8_t *const seen = mapping.seen();
    const uint64_t       length = mapping.bytes();
    for (; at + word <= length; at += word)
        if (__builtin_memcmp(view + at, seen + at, word) != 0) break;
    while (at < length && view[at] == seen[at]) at++;
    return at;
}

uint64_t BufferMapTransfer::change_end(const BufferMapping &mapping, uint64_t from) const
{
    AV_SCOPE("BufferMapTransfer::change_end");
    const uint8_t *const view = mapping.at();
    const uint8_t *const seen = mapping.seen();
    const uint64_t       length = mapping.bytes();
    uint64_t             at = from + 1u;
    for (; at + word <= length; at += word) {
        uint64_t changed = 0u, kept = 0u;
        __builtin_memcpy(&changed, view + at, word);
        __builtin_memcpy(&kept, seen + at, word);
        const uint64_t difference = changed ^ kept;
        const uint64_t equal = (difference - low_bytes) & ~difference & high_bits;
        if (equal != 0u) return at + static_cast<uint64_t>(__builtin_ctzll(equal)) / 8u;
    }
    while (at < length && view[at] != seen[at]) at++;
    return at;
}

}
