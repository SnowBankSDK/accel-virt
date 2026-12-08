#ifndef AV_DEVICE_EXECUTOR_CL_READ_AHEAD_HPP
#define AV_DEVICE_EXECUTOR_CL_READ_AHEAD_HPP

#include "core/support/keyed_slots.hpp"
#include "executor/opencl/staging_bytes.hpp"

#include <CL/cl.h>

#include <stddef.h>
#include <stdint.h>

namespace av {

class ByteLedger;
template <typename Key, typename Kind, typename Detail>
class HostObjectRegistry;

namespace clproto {
enum class HandleKind : uint8_t;
}

// Serves a session's small reads of one buffer from one larger read, and forgets it at the session's next command
// that is not a read: so it holds only memory whose bytes nothing but this session's later commands change, which
// is so only when the larger read was ordered after every command still able to write it.
class ClReadAhead {
public:
    static constexpr size_t cache_bytes = 8u << 20;

    ClReadAhead(const KeyedSlots<uint64_t, uint64_t> &shares,
                const HostObjectRegistry<uint64_t, clproto::HandleKind, void *> &handles);
    ClReadAhead(const ClReadAhead &) = delete;
    ClReadAhead &operator=(const ClReadAhead &) = delete;

    [[nodiscard]] bool read(cl_command_queue queue, cl_mem buffer, size_t offset, size_t size, void *into,
                            cl_int &result);
    void               forget();
    void use_host_ram(ByteLedger *ledger);
    void release_staging();

private:
    [[nodiscard]] bool written_elsewhere(cl_mem buffer) const;
    [[nodiscard]] bool ordered_alone(cl_command_queue queue) const;

    const KeyedSlots<uint64_t, uint64_t>                            &shares_;
    const HostObjectRegistry<uint64_t, clproto::HandleKind, void *> &handles_;
    StagingBytes     bytes_;
    cl_command_queue queue_;
    cl_mem           buffer_;
    size_t           offset_;
    size_t           held_;
};

}

#endif
