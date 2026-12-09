#ifndef AV_GLICD_PINNED_BUFFERS_HPP
#define AV_GLICD_PINNED_BUFFERS_HPP

#include "core/support/status.hpp"

#include <stdint.h>

namespace av {
class HostAllocation;
}

namespace av::icd {
class HostChannel;
}

namespace av::glicd {

class SliceGroups;

class PinnedBuffers {
public:
    static constexpr uint32_t target = 0x9160u;

    PinnedBuffers(icd::HostChannel &channel, SliceGroups &groups, uint32_t group);
    PinnedBuffers(const PinnedBuffers &) = delete;
    PinnedBuffers &operator=(const PinnedBuffers &) = delete;

    void     bind(uint32_t buffer);
    uint32_t bound() const;
    [[nodiscard]] Status lend(const void *address, uint64_t bytes, HostAllocation *&lent, uint64_t &offset);
    [[nodiscard]] Status pin(uint32_t buffer, HostAllocation &lent);
    void                 decline(HostAllocation &lent);
    bool                 pinned(uint32_t buffer) const;
    void                 give_back(uint32_t buffer);
    void                 forget(int32_t count, const uint32_t *buffers);
    void                 reclaim();
    uint32_t             held() const;
    void                 release();

private:
    static constexpr uint64_t page_bytes = 4096u;

    [[nodiscard]] Status spare();
    [[nodiscard]] Status keep(uint32_t buffer, HostAllocation &lent);
    void                 retire(HostAllocation &lent);

    icd::HostChannel &channel_;
    SliceGroups      &groups_;
    uint32_t          group_;
    uint32_t          bound_;
};

}

#endif
