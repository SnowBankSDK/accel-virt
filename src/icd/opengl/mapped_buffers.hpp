#ifndef AV_GLICD_MAPPED_BUFFERS_HPP
#define AV_GLICD_MAPPED_BUFFERS_HPP

#include "icd/common/once_latch.hpp"
#include "icd/common/open_mappings.hpp"
#include "icd/opengl/buffer_map_transfer.hpp"
#include "icd/opengl/buffer_mapping.hpp"
#include "icd/opengl/queued_forgets.hpp"
#include "icd/opengl/sliced_buffers.hpp"

#include "core/support/keyed_slots.hpp"

#include <stdint.h>

namespace av {
class DriverLog;
}

namespace av {
class BlockSource;
class ClientTransport;
class StateWriter;
class ThreadLock;
}

namespace av::glicd {

class BufferShadows;
class SlicedBuffers;
struct MappedBuffersProbe;

class MappedBuffers {
public:
    static constexpr int64_t  whole_buffer = SlicedBuffers::whole_buffer;
    enum : uint32_t {
        gl_no_error = 0u, gl_invalid_value = 0x0501u, gl_invalid_operation = 0x0502u, gl_out_of_memory = 0x0505u,
        gl_buffer_size = 0x8764u, gl_read_only = 0x88B8u, gl_write_only = 0x88B9u, gl_read_write = 0x88BAu,
        gl_buffer_access = 0x88BBu, gl_buffer_mapped = 0x88BCu, gl_buffer_access_flags = 0x911Fu,
        gl_buffer_map_length = 0x9120u, gl_buffer_map_offset = 0x9121u, gl_buffer_storage_flags = 0x8220u,
    };
    enum : uint32_t {
        no_buffer = 0u, mutable_storage = 1u, immutable_storage = 2u, memory_storage = 3u, pinned_storage = 4u
    };

    MappedBuffers(BlockSource &memory, BufferShadows &shadows, SlicedBuffers &slices, ThreadLock &group_lock,
                  DriverLog &log);
    ~MappedBuffers();
    MappedBuffers(const MappedBuffers &) = delete;
    MappedBuffers &operator=(const MappedBuffers &) = delete;

    uint32_t map(ClientTransport &wire, uint32_t buffer, int64_t offset, int64_t length, uint32_t access,
                 void *&pointer);
    uint32_t unmap(ClientTransport &wire, uint32_t buffer);
    uint32_t flush_range(ClientTransport &wire, uint32_t buffer, int64_t offset, int64_t length);
    void    *pointer_of(uint32_t buffer);
    bool     map_state(ClientTransport &wire, uint32_t buffer, uint32_t pname, int64_t &value);
    void     keep_flags(uint32_t buffer, uint32_t flags);
    void     await_flags(uint32_t buffer, uint32_t flags);
    void     keep_mutable(uint32_t buffer);
    void     refresh_persistent(ClientTransport &wire);
    void     wrote(uint32_t buffer, uint64_t offset, uint64_t length, const void *bytes);
    void     host_writes(ClientTransport &wire, uint32_t buffer);
    void     host_writes_any(ClientTransport &wire);
    bool     holds(uint32_t buffer);
    void     replace(uint32_t buffer, int64_t size, bool with_data);
    void     refill(uint32_t buffer, int64_t size, bool with_data);
    bool     refuses_subdata(ClientTransport &wire, uint32_t buffer);
    void     flush_persistent(ClientTransport &wire);
    void     order_persistent(ClientTransport &wire);
    void     forget(int32_t count, const uint32_t *buffers);
    bool     holds_for_sharer(uint32_t buffer) const;
    [[nodiscard]] Status end_for_sharer(uint32_t buffer);
    void     release();
    uint32_t held() const;

    void report(StateWriter &writer) const;

    bool invariants_hold() const;

private:
    enum : uint8_t { shown_held = 1u, shown_known = 2u };

    BufferMapping       *find(uint32_t buffer);
    const BufferMapping *find(uint32_t buffer) const;
    void                 drop(BufferMapping &mapping);
    void                 settle();
    void                 end(uint32_t buffer);
    void                 end_store(uint32_t buffer);
    void                 lose_flags(uint32_t buffer);
    uint8_t              standing(uint32_t buffer) const;
    [[nodiscard]] Status show(uint32_t buffer);
    void                 unshow(uint32_t buffer);
    void                 log_once();
    void                 hear_verdict(ClientTransport &wire, uint32_t buffer);
    bool storage_of(ClientTransport &wire, uint32_t buffer, uint32_t &state, uint32_t &flags, int64_t &size);
    bool size_of(ClientTransport &wire, uint32_t buffer, int64_t &size);
    bool flags_state(ClientTransport &wire, uint32_t buffer, int64_t &value);
    void learn(uint32_t buffer, uint32_t state, uint32_t flags);
    void keep_known(uint32_t buffer, uint8_t state);

    BufferShadows                     &shadows_;
    SlicedBuffers                     &slices_;
    ThreadLock                        &group_lock_;
    KeyedSlots<uint32_t, uint32_t>     kept_flags_;
    KeyedSlots<uint32_t, uint8_t>      awaited_;
    KeyedSlots<uint32_t, uint8_t>      known_;
    KeyedSlots<uint32_t, uint8_t>      shown_;
    QueuedForgets                      ended_;
    DriverLog                         &log_;
    BufferMapTransfer                  transfer_;
    icd::OpenMappings<BufferMapping>   mappings_;
    uint32_t                           persistent_writers_;
    uint32_t                           seen_writers_;
    icd::OnceLatch                 logged_;

    friend struct MappedBuffersProbe;
};

}

#endif
