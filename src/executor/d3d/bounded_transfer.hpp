#ifndef AV_BOUNDED_TRANSFER_HPP
#define AV_BOUNDED_TRANSFER_HPP

#include <stdint.h>

namespace av {

class BoundedTransfer {
public:
    // Every session's work runs in one queue of the host device, in turn: a piece is what another session's frame can
    // find ahead of it, and PCIe at the link speed of an idle GPU carries this much in under a millisecond.
    static constexpr uint64_t most_bytes = uint64_t{2} << 20u;

    BoundedTransfer(uint64_t units, uint64_t unit_bytes);

    bool split() const;
    bool next(uint64_t &first, uint64_t &count);

    bool invariants_hold() const;

private:
    uint64_t units_;
    uint64_t per_piece_;
    uint64_t done_;
};

}

#endif
