#ifndef AV_EXECUTOR_SHARES_HPP
#define AV_EXECUTOR_SHARES_HPP

#include "core/support/status.hpp"
#include "device/abi/av_executor.h"
#include "proto/context/context_capacity.hpp"
#include "proto/context/device_uuid.hpp"
#include "proto/context/sub_api.hpp"

#include <stdint.h>

namespace av {

class ExecutorLibrary;
class Host;
class SessionGate;
struct ExecutorSharesProbe;

class ExecutorShares {
public:
    static constexpr uint32_t capacity = context_capacity::contexts;
    static constexpr uint32_t uuid_bytes = DeviceUuid::bytes;

    ExecutorShares(Host &host, const ExecutorLibrary &library);
    ~ExecutorShares();
    ExecutorShares(const ExecutorShares &) = delete;
    ExecutorShares &operator=(const ExecutorShares &) = delete;

    [[nodiscard]] Status initialize();
    [[nodiscard]] Status publish(uint32_t id, const uint8_t *uuid, AvExecutor *executor, SessionGate *gate = nullptr);
    void                 withdraw(uint32_t id, const AvExecutor *executor);
    void                 await_unused(const AvExecutor *executor);
    AvExecutor         *create_sharing(SubApi api, uint32_t share_id, const uint8_t *uuid,
                                        const AvContextOptions &options);
    AvExecutor         *join(uint32_t share_id, const uint8_t *uuid, SessionGate *&gate);
    void                 leave(const AvExecutor *executor);
    uint32_t             published();

    bool invariants_hold() const;

private:
    static constexpr uint32_t none = capacity;

    uint32_t index_of(uint32_t id) const;
    uint32_t index_using(const AvExecutor *executor) const;
    bool     on_gpu(uint32_t index, const uint8_t *uuid) const;
    void     vacate(uint32_t index);

    Host                  &host_;
    const ExecutorLibrary &library_;
    void                  *lock_;
    uint32_t               ids_[capacity];
    DeviceUuid             uuids_[capacity];
    AvExecutor           *executors_[capacity];
    SessionGate          *gates_[capacity];
    uint32_t               users_[capacity];
    bool                   withdrawn_[capacity];
    void                  *waiters_[capacity];

    friend struct ExecutorSharesProbe;
};

}

#endif
