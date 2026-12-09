#ifndef AV_GLICD_BUFFER_MAP_TRANSFER_HPP
#define AV_GLICD_BUFFER_MAP_TRANSFER_HPP

#include "core/support/status.hpp"

#include <stddef.h>
#include <stdint.h>

namespace av {
class BlockSource;
class ClientTransport;
}

namespace av::glicd {

class BufferMapping;
class BufferShadows;

class BufferMapTransfer {
public:
    static constexpr uint64_t merge_gap = 256u;
    static constexpr size_t   scratch_bytes = size_t{64} << 10u;

    BufferMapTransfer(BlockSource &memory, BufferShadows &shadows);
    BufferMapTransfer(const BufferMapTransfer &) = delete;
    BufferMapTransfer &operator=(const BufferMapTransfer &) = delete;

    [[nodiscard]] Status start(ClientTransport &wire, BufferMapping &mapping);
    void flush(ClientTransport &wire, BufferMapping &mapping, uint64_t offset, uint64_t length);
    void write_back(ClientTransport &wire, BufferMapping &mapping);
    void refresh(ClientTransport &wire, BufferMapping &mapping);
    void wrote(BufferMapping &mapping, uint64_t offset, uint64_t length, const uint8_t *bytes);
    void close(BufferMapping &mapping);

private:
    static constexpr uint64_t word = 8u;
    static constexpr uint64_t low_bytes = 0x0101010101010101ull;
    static constexpr uint64_t high_bits = 0x8080808080808080ull;

    bool     starts_blank(const BufferMapping &mapping) const;
    bool     host_may_have_written(const BufferMapping &mapping) const;
    void     read(ClientTransport &wire, const BufferMapping &mapping);
    void     read_over(ClientTransport &wire, BufferMapping &mapping);
    void     merge(uint8_t *view, uint8_t *seen, uint64_t count) const;
    void     send(ClientTransport &wire, const BufferMapping &mapping, uint64_t at, uint64_t end);
    void     sent(BufferMapping &mapping, uint64_t at, uint64_t end);
    void     send_changes(ClientTransport &wire, BufferMapping &mapping, uint64_t gap);
    uint64_t next_change(const BufferMapping &mapping, uint64_t at) const;
    uint64_t change_end(const BufferMapping &mapping, uint64_t from) const;

    BlockSource   &memory_;
    BufferShadows &shadows_;
    uint8_t        scratch_[scratch_bytes];
};

}

#endif
