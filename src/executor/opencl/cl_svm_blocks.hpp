#ifndef AV_CL_SVM_BLOCKS_HPP
#define AV_CL_SVM_BLOCKS_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"

#include <CL/cl.h>

#include <stdint.h>

namespace av {

class BlockSource;
class ClKernelArguments;
class ClPointerUses;

// The SVM blocks a session allocated, each with the context that allocated it. A runtime frees a block only through
// that context (the ICD loader returns at once on none, and NEO and rusticl look the block up in the context they are
// handed), so the guest's clSVMFree names only the block: the executor frees it through its own context, on which it
// holds a reference until then, whatever context the guest named or released. A block its owner let go of is freed
// once nothing holds it - no kernel argument names it and no command that reached it is still to run - and whatever
// the guest left allocated when the session ends.
class ClSvmBlocks {
public:
    ClSvmBlocks(BlockSource &blocks, const ClKernelArguments &arguments, const ClPointerUses &uses);
    ClSvmBlocks(const ClSvmBlocks &) = delete;
    ClSvmBlocks &operator=(const ClSvmBlocks &) = delete;

    [[nodiscard]] Status make_room();
    [[nodiscard]] bool   keep(cl_context context, void *block);
    [[nodiscard]] bool   let_go(void *block);
    void                *unheld() const;
    bool                 awaits_work() const;
    void                *any() const;
    void                 free(void *block);

    uint32_t count() const;
    uint32_t held_back() const;

    bool invariants_hold() const;

private:
    struct Block {
        cl_context context_;
        bool       let_go_;
    };

    bool held(uint64_t key) const;

    const ClKernelArguments    &arguments_;
    const ClPointerUses        &uses_;
    KeyedSlots<uint64_t, Block> blocks_;
};

}

#endif
