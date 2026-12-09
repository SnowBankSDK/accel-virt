#include "icd/opengl/mapped_buffers.hpp"

#include "core/platform/thread_lock_hold.hpp"
#include "core/trace/function_scope.hpp"
#include "core/trace/state_writer.hpp"
#include "core/log/driver_log.hpp"
#include "icd/opengl/buffer_shadows.hpp"
#include "icd/opengl/sliced_buffers.hpp"
#include "proto/client/client_transport.hpp"
#include "proto/submission/channel_counter.hpp"

#include "gl_dispatch_client.h"
#include "proto/generated/glmem/glmem_dispatch_client.h"

namespace av::glicd {

namespace {

constexpr uint32_t known_access = 0x00FFu;
constexpr uint32_t coherent_bit = 0x0080u;
constexpr uint32_t dynamic_storage = 0x0100u;
constexpr uint32_t storage_access =
    BufferMapping::map_read | BufferMapping::map_write | BufferMapping::map_persistent | coherent_bit;
// GL 4.6 Table 6.2: glBufferData gives the storage these flags, and so does pinned memory (AMD_pinned_memory: the buffer
// is no different from one glBufferData made).
constexpr uint32_t mutable_flags = BufferMapping::map_read | BufferMapping::map_write | dynamic_storage;

// GL 4.6 6.3 maps a store the GL made; EXT_external_objects maps none that is a memory object's, and a name with no
// store is no buffer to map.
bool mappable(uint32_t state)
{
    AV_SCOPE("mappable");
    return state == MappedBuffers::mutable_storage || state == MappedBuffers::immutable_storage;
}

uint32_t access_error(uint32_t access)
{
    AV_SCOPE("access_error");
    constexpr uint32_t read_write = BufferMapping::map_read | BufferMapping::map_write;
    constexpr uint32_t not_with_read =
        BufferMapping::map_invalidate_range | BufferMapping::map_invalidate_buffer | BufferMapping::map_unsynchronized;
    if ((access & ~known_access) != 0u) return MappedBuffers::gl_invalid_value;
    if ((access & read_write) == 0u) return MappedBuffers::gl_invalid_operation;
    if ((access & coherent_bit) != 0u && (access & BufferMapping::map_persistent) == 0u)
        return MappedBuffers::gl_invalid_operation;
    if ((access & BufferMapping::map_read) != 0u && (access & not_with_read) != 0u)
        return MappedBuffers::gl_invalid_operation;
    if ((access & BufferMapping::map_flush_explicit) != 0u && (access & BufferMapping::map_write) == 0u)
        return MappedBuffers::gl_invalid_operation;
    return MappedBuffers::gl_no_error;
}

}

MappedBuffers::MappedBuffers(BlockSource &memory, BufferShadows &shadows, SlicedBuffers &slices, ThreadLock &group_lock,
                             DriverLog &log)
    : shadows_(shadows), slices_(slices), group_lock_(group_lock), kept_flags_(memory, Pool::paged),
      awaited_(memory, Pool::paged), known_(memory, Pool::paged), shown_(memory, Pool::paged), ended_(memory),
      log_(log), transfer_(memory, shadows), mappings_(memory), persistent_writers_(0u), seen_writers_(0u), logged_()
{
    AV_SCOPE("MappedBuffers::MappedBuffers");
}

MappedBuffers::~MappedBuffers()
{
    AV_SCOPE("MappedBuffers::~MappedBuffers");
    release();
}

uint32_t MappedBuffers::map(ClientTransport &wire, uint32_t buffer, int64_t offset, int64_t length, uint32_t access,
                            void *&pointer)
{
    AV_SCOPE("MappedBuffers::map");
    pointer = nullptr;
    settle();
    if (slices_.holds(buffer)) return slices_.map(buffer, offset, length, access, pointer);
    const uint32_t refused = access_error(access);
    if (refused != gl_no_error) return refused;
    if (offset < 0 || (length < 0 && length != whole_buffer)) return gl_invalid_value;
    if (length == 0) return gl_invalid_operation;
    if (buffer == 0u || find(buffer) != nullptr) return gl_invalid_operation;
    uint32_t state = no_buffer;
    uint32_t flags = 0u;
    int64_t  size = -1;
    if (!storage_of(wire, buffer, state, flags, size) || !mappable(state) || (access & storage_access & ~flags) != 0u)
        return gl_invalid_operation;
    if (size >= 0) shadows_.sized(buffer, static_cast<uint64_t>(size));
    else if (!size_of(wire, buffer, size)) return gl_invalid_operation;
    const int64_t mapped = length == whole_buffer ? size : length;
    if (offset > size || mapped > size - offset) return gl_invalid_value;
    if (mapped == 0) return gl_invalid_value;
    if (static_cast<uint64_t>(mapped) > BufferMapping::max_length) return gl_out_of_memory;
    BufferMapping *mapping = nullptr;
    if (mappings_.stage(BufferMapping(buffer, static_cast<uint64_t>(offset), static_cast<uint64_t>(mapped), access),
                        mapping) != Status::ok)
        return gl_out_of_memory;
    if (show(buffer) != Status::ok) {
        mappings_.close(*mapping);
        return gl_out_of_memory;
    }
    if (transfer_.start(wire, *mapping) != Status::ok) {
        mappings_.close(*mapping);
        unshow(buffer);
        return gl_out_of_memory;
    }
    log_once();
    if (mapping->persistent_writes()) persistent_writers_++;
    if (mapping->writes_readers_see()) seen_writers_++;
    if ((access & BufferMapping::map_persistent) != 0u) wire.note(ChannelCounter::copied_mappings, 1u);
    pointer = mapping->at();
    return gl_no_error;
}

uint32_t MappedBuffers::unmap(ClientTransport &wire, uint32_t buffer)
{
    AV_SCOPE("MappedBuffers::unmap");
    settle();
    if (slices_.holds(buffer)) return slices_.unmap(buffer);
    BufferMapping *const mapping = find(buffer);
    if (mapping == nullptr) return gl_invalid_operation;
    transfer_.write_back(wire, *mapping);
    drop(*mapping);
    return gl_no_error;
}

// A flushed range is sent at once: those are the client's writes the server sees in the commands that follow
// (ARB_buffer_storage), and only those, so no byte between two flushed ranges crosses over what the host holds.
uint32_t MappedBuffers::flush_range(ClientTransport &wire, uint32_t buffer, int64_t offset, int64_t length)
{
    AV_SCOPE("MappedBuffers::flush_range");
    settle();
    if (slices_.holds(buffer)) return slices_.mark(buffer, offset, length);
    BufferMapping *const mapping = find(buffer);
    if (offset < 0 || length < 0) return gl_invalid_value;
    if (mapping == nullptr) return gl_invalid_operation;
    const Status flushable = mapping->flushable(static_cast<uint64_t>(offset), static_cast<uint64_t>(length));
    if (flushable == Status::invalid_state) return gl_invalid_operation;
    if (flushable != Status::ok) return gl_invalid_value;
    transfer_.flush(wire, *mapping, static_cast<uint64_t>(offset), static_cast<uint64_t>(length));
    return gl_no_error;
}

void *MappedBuffers::pointer_of(uint32_t buffer)
{
    AV_SCOPE("MappedBuffers::pointer_of");
    settle();
    if (slices_.holds(buffer)) return slices_.pointer_of(buffer);
    const BufferMapping *const mapping = find(buffer);
    return mapping != nullptr ? mapping->at() : nullptr;
}

void MappedBuffers::keep_flags(uint32_t buffer, uint32_t flags)
{
    AV_SCOPE("MappedBuffers::keep_flags");
    settle();
    if (buffer == 0u) return;
    static_cast<void>(awaited_.erase(buffer));
    uint32_t  slot = 0u;
    uint32_t *kept = kept_flags_.find(buffer);
    if (kept == nullptr && kept_flags_.insert(buffer, flags, slot) == Status::ok) kept = kept_flags_.find(buffer);
    if (kept != nullptr) {
        *kept = flags;
        static_cast<void>(known_.erase(buffer));
        if (show(buffer) == Status::ok) return;
    }
    lose_flags(buffer);
}

// Immutable storage whose flags cannot be held leaves what refill counts on untrue, so the shadows stop being trusted.
void MappedBuffers::lose_flags(uint32_t buffer)
{
    AV_SCOPE("MappedBuffers::lose_flags");
    end(buffer);
    shadows_.distrust();
}

// Storage glBufferData made (or that pinned memory gives) keeps its flags whatever store a later glBufferData makes;
// only a call that makes immutable storage or deletes the buffer, here or in the share group, ends what is known.
void MappedBuffers::keep_mutable(uint32_t buffer)
{
    AV_SCOPE("MappedBuffers::keep_mutable");
    keep_known(buffer, mutable_storage);
}

// Mutable storage, or a memory object's store, whose flags the application never gave.
void MappedBuffers::keep_known(uint32_t buffer, uint8_t state)
{
    AV_SCOPE("MappedBuffers::keep_known");
    settle();
    if (buffer == 0u) return;
    static_cast<void>(awaited_.erase(buffer));
    if (kept_flags_.erase(buffer)) unshow(buffer);
    uint32_t       slot = 0u;
    uint8_t *const known = known_.find(buffer);
    if (known != nullptr) *known = state;
    else if (known_.insert(buffer, state, slot) != Status::ok) return;
    if (show(buffer) == Status::ok) return;
    static_cast<void>(known_.erase(buffer));
    unshow(buffer);
}

// The flags of a storage call the ICD did not wait on: a load that makes many buffers does not wait on the host once for
// each. They hold once the host's storage of the buffer, first asked when they are read, is the one the call made.
void MappedBuffers::await_flags(uint32_t buffer, uint32_t flags)
{
    AV_SCOPE("MappedBuffers::await_flags");
    keep_flags(buffer, flags);
    uint32_t slot = 0u;
    if (buffer != 0u && kept_flags_.find(buffer) != nullptr && awaited_.insert(buffer, 1u, slot) != Status::ok)
        lose_flags(buffer);
}

// The host records the store a call made as the application gave it, and whether the GL refused the last store call
// this context sent on the buffer. A refusal, or storage another call has made since, means the flags the call kept do
// not hold (GL 4.6 2.3.1), and nothing of the call is kept: neither the flags nor the size and blank start the shadows
// took from it, since the store they describe is not the buffer's. What the host recorded is known instead.
void MappedBuffers::hear_verdict(ClientTransport &wire, uint32_t buffer)
{
    AV_SCOPE("MappedBuffers::hear_verdict");
    uint8_t awaited = 0u;
    if (!awaited_.take(buffer, awaited)) return;
    uint32_t              state = no_buffer;
    uint32_t              flags = 0u;
    uint64_t              size = 0u;
    uint32_t              refused = 0u;
    const uint32_t *const kept = kept_flags_.find(buffer);
    if (glmemproto::av_glmem_BufferStorageState(wire, buffer, &state, &flags, &size, &refused) && refused == 0u &&
        state == immutable_storage && kept != nullptr && flags == *kept)
        return;
    end(buffer);
    shadows_.forget(buffer);
    learn(buffer, state, flags);
}

// What is known of a buffer's storage, asked of the host once when nothing is and kept as the host recorded it: its
// state, the flags it was made with (pinned pages are storage as glBufferData makes it, AMD_pinned_memory) and, when
// the host was asked, its size.
bool MappedBuffers::storage_of(ClientTransport &wire, uint32_t buffer, uint32_t &state, uint32_t &flags, int64_t &size)
{
    AV_SCOPE("MappedBuffers::storage_of");
    hear_verdict(wire, buffer);
    size = -1;
    if (const uint32_t *const kept = kept_flags_.find(buffer)) {
        state = immutable_storage;
        flags = *kept;
        return true;
    }
    if (const uint8_t *const known = known_.find(buffer)) {
        state = *known;
        flags = state == mutable_storage ? mutable_flags : 0u;
        return true;
    }
    uint64_t bytes = 0u;
    uint32_t refused = 0u;
    if (!glmemproto::av_glmem_BufferStorageState(wire, buffer, &state, &flags, &bytes, &refused)) return false;
    learn(buffer, state, flags);
    if (state == pinned_storage) state = mutable_storage;
    if (state == mutable_storage) flags = mutable_flags;
    if (bytes <= static_cast<uint64_t>(INT64_MAX)) size = static_cast<int64_t>(bytes);
    return true;
}

bool MappedBuffers::size_of(ClientTransport &wire, uint32_t buffer, int64_t &size)
{
    AV_SCOPE("MappedBuffers::size_of");
    uint64_t known = 0u;
    if (shadows_.size_of(buffer, known)) {
        size = static_cast<int64_t>(known);
        return true;
    }
    size = -1;
    glproto::av_glGetNamedBufferParameteri64v(wire, buffer, gl_buffer_size, &size);
    if (size < 0) return false;
    shadows_.sized(buffer, static_cast<uint64_t>(size));
    return true;
}

// BUFFER_STORAGE_FLAGS as the application made the storage, which the host's GL does not hold (it adds the dynamic
// storage the ICD's own writes need); only a memory object's store, whose flags the application never gave, and a name
// with no buffer are left to the host's GL.
bool MappedBuffers::flags_state(ClientTransport &wire, uint32_t buffer, int64_t &value)
{
    AV_SCOPE("MappedBuffers::flags_state");
    if (buffer == 0u || slices_.storage_flags(buffer, value)) return true;
    uint32_t state = no_buffer;
    uint32_t flags = 0u;
    int64_t  size = -1;
    if (!storage_of(wire, buffer, state, flags, size) || !mappable(state)) return false;
    value = static_cast<int64_t>(flags);
    return true;
}

void MappedBuffers::learn(uint32_t buffer, uint32_t state, uint32_t flags)
{
    AV_SCOPE("MappedBuffers::learn");
    if (state == immutable_storage) keep_flags(buffer, flags);
    if (state == memory_storage) keep_known(buffer, memory_storage);
    if (state == mutable_storage || state == pinned_storage) keep_mutable(buffer);
}

bool MappedBuffers::refuses_subdata(ClientTransport &wire, uint32_t buffer)
{
    AV_SCOPE("MappedBuffers::refuses_subdata");
    settle();
    const uint32_t    *kept = kept_flags_.find(buffer);
    if (kept != nullptr && (*kept & dynamic_storage) == 0u) hear_verdict(wire, buffer);
    kept = kept_flags_.find(buffer);
    if (kept != nullptr && (*kept & dynamic_storage) == 0u) return true;
    const BufferMapping *const mapping = find(buffer);
    return mapping != nullptr && (mapping->access() & BufferMapping::map_persistent) == 0u;
}

bool MappedBuffers::map_state(ClientTransport &wire, uint32_t buffer, uint32_t pname, int64_t &value)
{
    AV_SCOPE("MappedBuffers::map_state");
    settle();
    if (pname == gl_buffer_storage_flags) return flags_state(wire, buffer, value);
    const BufferMapping *mapping = find(buffer);
    uint32_t             access = mapping != nullptr ? mapping->access() : 0u;
    uint64_t             offset = mapping != nullptr ? mapping->offset() : 0u;
    uint64_t             bytes = mapping != nullptr ? mapping->bytes() : 0u;
    static_cast<void>(slices_.mapping(buffer, access, offset, bytes));
    const uint32_t       both = BufferMapping::map_read | BufferMapping::map_write;
    switch (pname) {
    case gl_buffer_mapped:
        value = mapping != nullptr || access != 0u ? 1 : 0;
        return true;
    case gl_buffer_access_flags:
        value = access;
        return true;
    case gl_buffer_map_offset:
        value = static_cast<int64_t>(offset);
        return true;
    case gl_buffer_map_length:
        value = static_cast<int64_t>(bytes);
        return true;
    case gl_buffer_access:
        value = (access & both) == BufferMapping::map_read    ? gl_read_only
                : (access & both) == BufferMapping::map_write ? gl_write_only
                                                              : gl_read_write;
        return true;
    default:
        return false;
    }
}

void MappedBuffers::flush_persistent(ClientTransport &wire)
{
    AV_SCOPE("MappedBuffers::flush_persistent");
    settle();
    if (seen_writers_ == 0u) return;
    mappings_.for_each([this, &wire](BufferMapping &mapping) {
        if (mapping.writes_readers_see()) transfer_.write_back(wire, mapping);
    });
}

void MappedBuffers::order_persistent(ClientTransport &wire)
{
    AV_SCOPE("MappedBuffers::order_persistent");
    settle();
    if (persistent_writers_ == 0u) return;
    mappings_.for_each([this, &wire](BufferMapping &mapping) {
        if (mapping.persistent_writes()) transfer_.write_back(wire, mapping);
    });
}

void MappedBuffers::refresh_persistent(ClientTransport &wire)
{
    AV_SCOPE("MappedBuffers::refresh_persistent");
    settle();
    mappings_.for_each([this, &wire](BufferMapping &mapping) {
        if ((mapping.access() & BufferMapping::map_persistent) != 0u) transfer_.refresh(wire, mapping);
    });
}

// A write the ICD sends itself lands in the buffer's shadow and in any mapping of its range, as what the client
// sees there: only a persistent mapping can be live under a sub-data write, and it shows the client what the server
// wrote.
void MappedBuffers::wrote(uint32_t buffer, uint64_t offset, uint64_t length, const void *bytes)
{
    AV_SCOPE("MappedBuffers::wrote");
    settle();
    shadows_.wrote(buffer, offset, length, bytes);
    BufferMapping *const mapping = find(buffer);
    if (mapping == nullptr || bytes == nullptr) return;
    transfer_.wrote(*mapping, offset, length, static_cast<const uint8_t *>(bytes));
}

// A command the host runs is about to write the buffer: what the client wrote into its persistent mapping before
// it reaches the host first, so the command's bytes land over it, and until the mapping is read again its
// write-backs send only the bytes the client changes.
void MappedBuffers::host_writes(ClientTransport &wire, uint32_t buffer)
{
    AV_SCOPE("MappedBuffers::host_writes");
    settle();
    shadows_.forget(buffer);
    BufferMapping *const mapping = find(buffer);
    if (mapping == nullptr) return;
    if (mapping->persistent_writes()) transfer_.write_back(wire, *mapping);
    mapping->host_wrote();
}

void MappedBuffers::host_writes_any(ClientTransport &wire)
{
    AV_SCOPE("MappedBuffers::host_writes_any");
    settle();
    shadows_.forget_all();
    mappings_.for_each([this, &wire](BufferMapping &mapping) {
        if (mapping.persistent_writes()) transfer_.write_back(wire, mapping);
        mapping.host_wrote();
    });
}

// A call that gives a buffer a new store may be refused, and a refused call has no effect (GL 4.6 2.3.1): whether a
// mapping here or the flags of immutable storage depend on the call decides whether the ICD waits for the host's verdict.
bool MappedBuffers::holds(uint32_t buffer)
{
    AV_SCOPE("MappedBuffers::holds");
    settle();
    return buffer != 0u && (find(buffer) != nullptr || kept_flags_.find(buffer) != nullptr);
}

// glBufferData, glBufferStorage and their pinned and memory-object forms, once the GL takes them, give a buffer a new
// store (GL 4.6 6.2): the shadow of the old one is gone, a mapping of it ends as though glUnmapBuffer ran first with
// nothing the client wrote into it reaching the new store, and the flags of the old storage no longer hold.
void MappedBuffers::replace(uint32_t buffer, int64_t size, bool with_data)
{
    AV_SCOPE("MappedBuffers::replace");
    settle();
    end(buffer);
    shadows_.respecify(buffer, size, with_data);
}

// glBufferData leaves storage mutable whether the GL takes it or not (GL 4.6 6.2): knowing it is mutable outlives the
// call, while the mapping and the shadow of the old store end as replace says. A context that never shared its objects
// holds the flags of every immutable storage it made (the slices hold the rest, and answer for those buffers first),
// and a call on one of those waits on the host's verdict, so a call it did not wait on made mutable storage.
void MappedBuffers::refill(uint32_t buffer, int64_t size, bool with_data)
{
    AV_SCOPE("MappedBuffers::refill");
    settle();
    end_store(buffer);
    shadows_.respecify(buffer, size, with_data);
    if (shadows_.trusted()) keep_mutable(buffer);
}

void MappedBuffers::forget(int32_t count, const uint32_t *buffers)
{
    AV_SCOPE("MappedBuffers::forget");
    settle();
    if (buffers == nullptr) return;
    for (int32_t at = 0; at < count; at++) end(buffers[at]);
}

// Another context of the share group reads which buffers this one maps or keeps storage flags for (a store there waits
// on the host's verdict for those) and which it knows the storage of, under the group lock, from its own thread: a
// store it replaces or a buffer it deletes ends that state here too (GL 4.6 6.2, 5.1.3), but only this context's thread
// may touch its mappings, so the name waits in ended_ until this context next uses them.
bool MappedBuffers::holds_for_sharer(uint32_t buffer) const
{
    AV_SCOPE("MappedBuffers::holds_for_sharer");
    const ThreadLockHold hold(group_lock_);
    const uint8_t *const shown = shown_.find(buffer);
    return buffer != 0u && shown != nullptr && (*shown & shown_held) != 0u;
}

Status MappedBuffers::end_for_sharer(uint32_t buffer)
{
    AV_SCOPE("MappedBuffers::end_for_sharer");
    const ThreadLockHold hold(group_lock_);
    if (buffer == 0u || shown_.find(buffer) == nullptr) return Status::ok;
    return ended_.add(buffer);
}

void MappedBuffers::release()
{
    AV_SCOPE("MappedBuffers::release");
    {
        const ThreadLockHold hold(group_lock_);
        shown_.clear();
        ended_.clear();
    }
    kept_flags_.clear();
    awaited_.clear();
    known_.clear();
    mappings_.for_each([this](BufferMapping &mapping) { transfer_.close(mapping); });
    mappings_.close_all();
    persistent_writers_ = 0u;
    seen_writers_ = 0u;
}

uint32_t MappedBuffers::held() const
{
    AV_SCOPE("MappedBuffers::held");
    return mappings_.count();
}

void MappedBuffers::report(StateWriter &writer) const
{
    AV_SCOPE("MappedBuffers::report");
    writer.open("mappings", 0u);
    writer.number("held", held());
    writer.number("persistent_writers", persistent_writers_);
    uint32_t index = 0u;
    mappings_.for_each([&writer, &index](const BufferMapping &mapping) { mapping.report(writer, index++); });
    writer.close();
}

bool MappedBuffers::invariants_hold() const
{
    AV_SCOPE("MappedBuffers::invariants_hold");
    uint32_t writers = 0u;
    uint32_t seen = 0u;
    mappings_.for_each([&writers, &seen](const BufferMapping &mapping) {
        writers += mapping.persistent_writes() ? 1u : 0u;
        seen += mapping.writes_readers_see() ? 1u : 0u;
    });
    bool shown = true;
    mappings_.for_each([this, &shown](const BufferMapping &mapping) {
        shown = shown && shown_.find(static_cast<uint32_t>(mapping.object())) != nullptr;
    });
    kept_flags_.for_each([this, &shown](uint32_t buffer, const uint32_t &) {
        shown = shown && shown_.find(buffer) != nullptr;
    });
    known_.for_each([this, &shown](uint32_t buffer, const uint8_t &state) {
        shown = shown && (state == mutable_storage || state == memory_storage) && kept_flags_.find(buffer) == nullptr &&
                shown_.find(buffer) != nullptr;
    });
    shown_.for_each([this, &shown](uint32_t buffer, const uint8_t &seen) {
        shown = shown && seen != 0u && seen == standing(buffer);
    });
    awaited_.for_each([this, &shown](uint32_t buffer, const uint8_t &) {
        shown = shown && kept_flags_.find(buffer) != nullptr;
    });
    return writers == persistent_writers_ && seen == seen_writers_ && shown && mappings_.invariants_hold() &&
           shown_.invariants_hold() && ended_.invariants_hold();
}

BufferMapping *MappedBuffers::find(uint32_t buffer)
{
    AV_SCOPE("MappedBuffers::find");
    return buffer != 0u ? mappings_.find(buffer, 0u) : nullptr;
}

const BufferMapping *MappedBuffers::find(uint32_t buffer) const
{
    AV_SCOPE("MappedBuffers::find");
    return buffer != 0u ? mappings_.find(buffer, 0u) : nullptr;
}

void MappedBuffers::drop(BufferMapping &mapping)
{
    AV_SCOPE("MappedBuffers::drop");
    if (mapping.persistent_writes()) persistent_writers_--;
    if (mapping.writes_readers_see()) seen_writers_--;
    const uint32_t buffer = static_cast<uint32_t>(mapping.object());
    transfer_.close(mapping);
    mappings_.close(mapping);
    unshow(buffer);
}

void MappedBuffers::settle()
{
    AV_SCOPE("MappedBuffers::settle");
    if (ended_.waiting() == 0u) return;
    for (;;) {
        uint32_t buffer = 0u;
        {
            const ThreadLockHold hold(group_lock_);
            if (!ended_.take(buffer)) return;
        }
        end(buffer);
    }
}

void MappedBuffers::end(uint32_t buffer)
{
    AV_SCOPE("MappedBuffers::end");
    end_store(buffer);
    if (known_.erase(buffer)) unshow(buffer);
}

// What a call that replaces the store ends: its mapping and the flags of its immutable storage.
void MappedBuffers::end_store(uint32_t buffer)
{
    AV_SCOPE("MappedBuffers::end_store");
    BufferMapping *const mapping = find(buffer);
    if (mapping != nullptr) drop(*mapping);
    static_cast<void>(awaited_.erase(buffer));
    if (kept_flags_.erase(buffer)) unshow(buffer);
}

// What a sharer reads of a buffer: held state (a mapping, kept flags) makes a store there wait on the host's verdict,
// and any known state is ended by a store or a delete there.
uint8_t MappedBuffers::standing(uint32_t buffer) const
{
    AV_SCOPE("MappedBuffers::standing");
    const bool held = find(buffer) != nullptr || kept_flags_.find(buffer) != nullptr;
    return static_cast<uint8_t>((held ? shown_held : 0u) | (known_.find(buffer) != nullptr ? shown_known : 0u));
}

Status MappedBuffers::show(uint32_t buffer)
{
    AV_SCOPE("MappedBuffers::show");
    const uint8_t        known = standing(buffer);
    const ThreadLockHold hold(group_lock_);
    if (uint8_t *const shown = shown_.find(buffer)) {
        *shown = known;
        return Status::ok;
    }
    uint32_t slot = 0u;
    return shown_.insert(buffer, known, slot);
}

void MappedBuffers::unshow(uint32_t buffer)
{
    AV_SCOPE("MappedBuffers::unshow");
    const uint8_t        known = standing(buffer);
    const ThreadLockHold hold(group_lock_);
    uint8_t *const       shown = shown_.find(buffer);
    if (shown != nullptr && known != 0u) *shown = known;
    if (shown != nullptr && known == 0u) static_cast<void>(shown_.erase(buffer));
}

void MappedBuffers::log_once()
{
    AV_SCOPE("MappedBuffers::log_once");
    if (!logged_.first()) return;
    log_.write("buffer maps are guest copies: filled at map from what the host holds, the bytes that "
               "changed written back at unmap, and before every command that reads buffers while a persistent "
               "map writes");
}

}
