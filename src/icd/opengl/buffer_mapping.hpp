#ifndef AV_GLICD_BUFFER_MAPPING_HPP
#define AV_GLICD_BUFFER_MAPPING_HPP

#include "core/support/status.hpp"
#include "icd/common/staged_mapping.hpp"

#include <stdint.h>

namespace av {
class StateWriter;
}

namespace av::glicd {

class BufferMapping : public icd::StagedMapping {
public:
    enum : uint32_t {
        map_read = 0x0001u, map_write = 0x0002u, map_invalidate_range = 0x0004u, map_invalidate_buffer = 0x0008u,
        map_flush_explicit = 0x0010u, map_unsynchronized = 0x0020u, map_persistent = 0x0040u,
        map_coherent = 0x0080u,
    };
    static constexpr uint64_t max_length = uint64_t{1} << 30u;

    BufferMapping();
    BufferMapping(uint32_t buffer, uint64_t offset, uint64_t length, uint32_t access);

    uint32_t buffer() const;
    uint32_t access() const;
    bool     persistent_writes() const;
    bool     writes_readers_see() const;
    bool     diffs() const;
    [[nodiscard]] Status flushable(uint64_t offset, uint64_t length) const;
    uint8_t *seen() const;
    void     hold_seen(uint8_t *seen);
    bool     stale() const;
    void     host_wrote();
    void     refreshed();

    void report(StateWriter &writer, uint32_t index) const;

    bool invariants_hold() const;

private:
    uint8_t *seen_;
    bool     stale_;
};

}

#endif
