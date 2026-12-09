#ifndef AV_OUTLIVING_BLOCKS_HPP
#define AV_OUTLIVING_BLOCKS_HPP

#include "core/platform/block_source.hpp"

#include <cstdint>
#include <cstdlib>

namespace av {

// What an owner keeps for a host driver past its own end is freed when the process ends; these blocks end with the
// test, after the driver's late callbacks have run into them.
class OutlivingBlocks final : public BlockSource {
public:
    OutlivingBlocks() : blocks_(), live_(0u) {}
    ~OutlivingBlocks()
    {
        for (std::uint32_t at = 0u; at < live_; at++) std::free(blocks_[at]);
    }

    void *allocate(size_t bytes, Pool) override
    {
        void *const block = live_ < most_blocks ? std::malloc(bytes) : nullptr;
        if (block != nullptr) blocks_[live_++] = block;
        return block;
    }
    void release(void *block) override
    {
        for (std::uint32_t at = 0u; at < live_; at++)
            if (blocks_[at] == block) blocks_[at] = blocks_[--live_];
        std::free(block);
    }
    void require_irql_at_most(Irql, const char *) override {}

    std::uint32_t live() const { return live_; }

private:
    static constexpr std::uint32_t most_blocks = 16u;

    void         *blocks_[most_blocks];
    std::uint32_t live_;
};

}

#endif
