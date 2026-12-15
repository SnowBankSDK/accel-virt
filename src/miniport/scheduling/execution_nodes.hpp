#ifndef AV_EXECUTION_NODES_HPP
#define AV_EXECUTION_NODES_HPP

#include "core/platform/platform.hpp"
#include "core/support/status.hpp"
#include "miniport/scheduling/engine_progress.hpp"
#include "miniport/scheduling/execution_node.hpp"

#include <stdint.h>

namespace av {

class InterruptNotification;
class StateWriter;

class ExecutionNodes {
public:
    // The host runs every context on a worker of its own, so the packets of one process need not wait behind
    // another's: the scheduler keeps two packets in flight a node, and a node each is what lets them overlap.
    static constexpr uint32_t count = 8u;

    explicit ExecutionNodes(Platform &platform);
    ExecutionNodes(const ExecutionNodes &) = delete;
    ExecutionNodes &operator=(const ExecutionNodes &) = delete;

    ExecutionNode       *find(uint32_t ordinal);
    [[nodiscard]] bool   responsive(uint32_t ordinal);
    void                 finish(const void *owner, uint64_t completed);
    uint32_t             release_overdue(uint64_t now, void **owners, uint32_t room, uint32_t &named);
    [[nodiscard]] Status complete(InterruptNotification &notification, uint32_t &returned);
    uint64_t             completed();
    void                 reset();
    void                 restart();

    void report(StateWriter &writer);

    bool invariants_hold() const;

private:
    Platform      &platform_;
    ExecutionNode  nodes_[count];
    EngineProgress progress_[count];
};

}

#endif
