#include "icd/opengl/buffer_mapping.hpp"

#include "core/trace/function_scope.hpp"
#include "core/trace/state_writer.hpp"

namespace av::glicd {

BufferMapping::BufferMapping() : seen_(nullptr), stale_(false)
{
    AV_SCOPE("BufferMapping::BufferMapping");
}

BufferMapping::BufferMapping(uint32_t buffer, uint64_t offset, uint64_t length, uint32_t access)
    : StagedMapping(buffer, 0u, offset, length, access), seen_(nullptr), stale_(false)
{
    AV_SCOPE("BufferMapping::BufferMapping");
}

uint32_t BufferMapping::buffer() const
{
    AV_SCOPE("BufferMapping::buffer");
    return static_cast<uint32_t>(object());
}

uint32_t BufferMapping::access() const
{
    AV_SCOPE("BufferMapping::access");
    return flags();
}

bool BufferMapping::persistent_writes() const
{
    AV_SCOPE("BufferMapping::persistent_writes");
    return (flags() & (map_persistent | map_write)) == (map_persistent | map_write);
}

bool BufferMapping::writes_readers_see() const
{
    AV_SCOPE("BufferMapping::writes_readers_see");
    return persistent_writes() && (flags() & map_coherent) != 0u;
}

// A write-back sends what the client changed unless the client names every range itself: an explicit map's
// unflushed bytes are undefined, but a coherent store's always reach the server (ARB_buffer_storage).
bool BufferMapping::diffs() const
{
    AV_SCOPE("BufferMapping::diffs");
    if ((flags() & map_write) == 0u) return false;
    return (flags() & map_flush_explicit) == 0u || (flags() & map_coherent) != 0u;
}

Status BufferMapping::flushable(uint64_t offset, uint64_t length) const
{
    AV_SCOPE("BufferMapping::flushable");
    if ((flags() & (map_write | map_flush_explicit)) != (map_write | map_flush_explicit))
        return Status::invalid_state;
    if (offset > bytes() || length > bytes() - offset) return Status::invalid_parameter;
    return Status::ok;
}

uint8_t *BufferMapping::seen() const
{
    AV_SCOPE("BufferMapping::seen");
    return seen_;
}

void BufferMapping::hold_seen(uint8_t *seen)
{
    AV_SCOPE("BufferMapping::hold_seen");
    seen_ = seen;
}

bool BufferMapping::stale() const
{
    AV_SCOPE("BufferMapping::stale");
    return stale_;
}

void BufferMapping::host_wrote()
{
    AV_SCOPE("BufferMapping::host_wrote");
    stale_ = true;
}

void BufferMapping::refreshed()
{
    AV_SCOPE("BufferMapping::refreshed");
    stale_ = false;
}

void BufferMapping::report(StateWriter &writer, uint32_t index) const
{
    AV_SCOPE("BufferMapping::report");
    writer.open("mapping", index);
    writer.number("buffer", buffer());
    writer.number("offset", offset());
    writer.number("length", bytes());
    writer.hex("access", flags());
    writer.flag("seen", seen_ != nullptr);
    writer.flag("stale", stale_);
    writer.close();
}

bool BufferMapping::invariants_hold() const
{
    AV_SCOPE("BufferMapping::invariants_hold");
    if (!StagedMapping::invariants_hold()) return false;
    if (seen_ == nullptr) return true;
    return at() != nullptr && seen_ != at() && (diffs() || (persistent_writes() && (flags() & map_read) != 0u));
}

}
