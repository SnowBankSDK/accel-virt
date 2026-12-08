#ifndef AV_CL_SVM_BLOCKS_HPP
#define AV_CL_SVM_BLOCKS_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"
#include "core/trace/function_scope.hpp"

#include <CL/cl.h>

#include <stdint.h>

namespace av {

class BlockSource;
class ClKernelArguments;
class ClPointerUses;

struct ClSvmBlocksProbe;

// The SVM blocks a session allocated, each with the context that allocated it. A runtime frees a block only through
// that context (the ICD loader returns at once on none, and NEO and rusticl look the block up in the context they are
// handed), so the guest's clSVMFree names only the block: the executor frees it through its own context, on which it
// holds a reference until then, whatever context the guest named or released. A block its owner let go of is freed
// once nothing holds it - no kernel argument names it and no command that reached it is still to run - and whatever
// the guest left allocated when the session ends. The blocks let go of are chained, so looking for one to free costs
// only them.
class ClSvmBlocks {
public:
    ClSvmBlocks(BlockSource &blocks, const ClKernelArguments &arguments, const ClPointerUses &uses);
    ClSvmBlocks(const ClSvmBlocks &) = delete;
    ClSvmBlocks &operator=(const ClSvmBlocks &) = delete;

    [[nodiscard]] Status make_room();
    [[nodiscard]] bool   keep(cl_context context, void *block);
    [[nodiscard]] bool   let_go(void *block);
    bool                 held(const void *block) const;
    template <typename Visitor>
    void  for_each_let_go(Visitor visit) const;
    bool  awaits_work() const;
    void *any() const;
    void  free(void *block);

    uint32_t count() const;
    uint32_t held_back() const;

    bool invariants_hold() const;

private:
    friend struct ClSvmBlocksProbe;

    static constexpr uint32_t no_slot = KeyedSlots<uint64_t, uint32_t>::no_slot;

    struct Block {
        cl_context context_;
        bool       let_go_;
        uint32_t   older_;
        uint32_t   newer_;
    };

    const ClKernelArguments    &arguments_;
    const ClPointerUses        &uses_;
    KeyedSlots<uint64_t, Block> blocks_;
    uint32_t                    newest_;
    uint32_t                    let_go_;
};

// Hands `visit` every block let go of, newest first; it may free the block it is handed.
template <typename Visitor>
void ClSvmBlocks::for_each_let_go(Visitor visit) const
{
    AV_SCOPE("ClSvmBlocks::for_each_let_go");
    for (uint32_t slot = newest_; slot != no_slot;) {
        const uint32_t older = blocks_.at(slot)->older_;
        visit(reinterpret_cast<void *>(static_cast<uintptr_t>(blocks_.key_at(slot))));
        slot = older;
    }
}

}

#endif
