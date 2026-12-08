#ifndef AV_CL_KERNEL_ARGUMENTS_HPP
#define AV_CL_KERNEL_ARGUMENTS_HPP

#include "core/support/keyed_slots.hpp"
#include "proto/generated/opencl/cl_dispatch_server.h"

#include <CL/cl.h>

#include <stdint.h>

namespace av {

class BlockSource;
class ClPointerUses;

// What each kernel's arguments name. A host driver need not keep alive the memory object, sampler or SVM block a
// kernel argument names (ROCclr and NEO keep the bare pointer), and the guest may let go of any of them before the
// kernel, so the executor holds a reference of its own on each memory object and sampler from the clSetKernelArg that
// names it until the argument names something else or the guest lets go of the kernel, and tells ClSvmBlocks which
// blocks an argument or the kernel's SVM pointer list names, whose free it holds back for as long. A launch reaches
// the blocks the kernel names when it is enqueued and goes on using them after an argument names another, so it is a
// use of each of them.
class ClKernelArguments {
public:
    explicit ClKernelArguments(BlockSource &blocks);
    ClKernelArguments(const ClKernelArguments &) = delete;
    ClKernelArguments &operator=(const ClKernelArguments &) = delete;

    static constexpr uint32_t most_arguments = 0x8000u;
    static constexpr uint32_t most_pointers = 0x8000u;

    [[nodiscard]] bool room_for(cl_kernel kernel, cl_uint index);
    [[nodiscard]] bool room_for_pointers(cl_kernel kernel, uint32_t count);
    void               name(cl_kernel kernel, cl_uint index, clproto::HandleKind kind, void *object);
    void               name_block(cl_kernel kernel, cl_uint index, void *block);
    void               name_pointer(cl_kernel kernel, uint32_t pointer, void *block);
    void               end_pointers(cl_kernel kernel, uint32_t count);
    [[nodiscard]] bool copy(cl_kernel from, cl_kernel to);
    [[nodiscard]] bool stage_launch(cl_kernel kernel, ClPointerUses &uses) const;
    void               forget(cl_kernel kernel);
    void               forget_all();

    bool     names_block(const void *block) const;
    uint32_t named() const;

    bool invariants_hold() const;

private:
    struct Named {
        void               *object_;
        void               *block_;
        clproto::HandleKind kind_;
    };

    // How far a kernel's argument slots reach, and how many of them name a block: a launch of a kernel that names none
    // has no use to stage.
    struct Reach {
        uint32_t width_;
        uint32_t blocks_;
    };

    bool reserve(cl_kernel kernel, uint32_t index);
    void replace(cl_kernel kernel, uint32_t index, const Named &next);
    void let_go(const Named &named);

    KeyedSlots<uint64_t, Named>    named_;
    KeyedSlots<uint64_t, Reach>    widths_;
};

}

#endif
