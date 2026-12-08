#ifndef AV_CLICD_CL_SVM_FREE_HPP
#define AV_CLICD_CL_SVM_FREE_HPP

#include "core/support/growable_array.hpp"
#include "core/support/object_pool.hpp"
#include "core/support/status.hpp"

#include <CL/cl.h>

#include <stdint.h>

namespace av {
class BlockSource;
class ClientTransport;
class ThreadLock;
}

namespace av::clicd {

class ClIcdRoot;
struct ClSvmFreeProbe;

// One clEnqueueSVMFree whose marker has not completed: the pointers it frees, who frees them, and the host user event
// that holds back the marker standing for the command until the free has run.
class ClSvmFree {
public:
    using Freed = void(CL_CALLBACK *)(cl_command_queue queue, cl_uint count, void *pointers[], void *user_data);

    ClSvmFree(BlockSource &memory, ObjectPool<ClSvmFree> &home, ThreadLock &lock, ClIcdRoot &root);
    ClSvmFree(const ClSvmFree &) = delete;
    ClSvmFree &operator=(const ClSvmFree &) = delete;

    [[nodiscard]] Status take(cl_command_queue queue, cl_context context, void *const *pointers, uint32_t count,
                              Freed freed, void *user_data);
    void                 gate(ClientTransport &wire, uint64_t done);
    void                 complete(cl_int status);

    bool invariants_hold() const;

private:
    friend struct ClSvmFreeProbe;

    void hand_back();

    ObjectPool<ClSvmFree> &home_;
    ThreadLock            &lock_;
    ClIcdRoot             &root_;
    GrowableArray<void *>  pointers_;
    cl_command_queue       queue_;
    cl_context             context_;
    Freed                  freed_;
    void                  *user_data_;
    ClientTransport       *wire_;
    uint64_t               done_;
};

}

#endif
