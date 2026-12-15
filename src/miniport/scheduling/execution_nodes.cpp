#include "miniport/scheduling/execution_nodes.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

ExecutionNodes::ExecutionNodes(Platform &platform)
    : platform_(platform),
      nodes_{ExecutionNode(platform, 0u), ExecutionNode(platform, 1u), ExecutionNode(platform, 2u),
             ExecutionNode(platform, 3u), ExecutionNode(platform, 4u), ExecutionNode(platform, 5u),
             ExecutionNode(platform, 6u), ExecutionNode(platform, 7u)},
      progress_{EngineProgress(platform, nodes_[0]), EngineProgress(platform, nodes_[1]),
                EngineProgress(platform, nodes_[2]), EngineProgress(platform, nodes_[3]),
                EngineProgress(platform, nodes_[4]), EngineProgress(platform, nodes_[5]),
                EngineProgress(platform, nodes_[6]), EngineProgress(platform, nodes_[7])}
{
    AV_SCOPE("ExecutionNodes::ExecutionNodes");
}

ExecutionNode *ExecutionNodes::find(uint32_t ordinal)
{
    AV_SCOPE("ExecutionNodes::find");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNodes::find");
    return ordinal < count ? &nodes_[ordinal] : nullptr;
}

bool ExecutionNodes::responsive(uint32_t ordinal)
{
    AV_SCOPE("ExecutionNodes::responsive");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNodes::responsive");
    return ordinal >= count || progress_[ordinal].responsive();
}

void ExecutionNodes::finish(const void *owner, uint64_t completed)
{
    AV_SCOPE("ExecutionNodes::finish");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNodes::finish");
    for (ExecutionNode &node : nodes_) node.finish(owner, completed);
}

uint32_t ExecutionNodes::release_overdue(uint64_t now, void **owners, uint32_t room, uint32_t &named)
{
    AV_SCOPE("ExecutionNodes::release_overdue");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNodes::release_overdue");
    uint32_t released = 0u;
    named = 0u;
    for (ExecutionNode &node : nodes_) {
        uint32_t listed = 0u;
        released += node.release_overdue(now, owners + named, room - named, &listed);
        named += listed;
    }
    return released;
}

Status ExecutionNodes::complete(InterruptNotification &notification, uint32_t &returned)
{
    AV_SCOPE("ExecutionNodes::complete");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNodes::complete");
    Status first = Status::ok;
    returned = 0u;
    for (ExecutionNode &node : nodes_) {
        uint32_t     taken_back = 0u;
        const Status status = node.complete(notification, &taken_back);
        returned += taken_back;
        if (first == Status::ok) first = status;
    }
    return first;
}

uint64_t ExecutionNodes::completed()
{
    AV_SCOPE("ExecutionNodes::completed");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNodes::completed");
    uint64_t total = 0u;
    for (ExecutionNode &node : nodes_) total += node.completed();
    return total;
}

void ExecutionNodes::reset()
{
    AV_SCOPE("ExecutionNodes::reset");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNodes::reset");
    for (ExecutionNode &node : nodes_) node.reset();
}

void ExecutionNodes::restart()
{
    AV_SCOPE("ExecutionNodes::restart");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNodes::restart");
    for (ExecutionNode &node : nodes_) node.restart();
}

void ExecutionNodes::report(StateWriter &writer)
{
    AV_SCOPE("ExecutionNodes::report");
    platform_.require_irql_at_most(Irql::dispatch, "ExecutionNodes::report");
    for (ExecutionNode &node : nodes_) node.report(writer);
}

bool ExecutionNodes::invariants_hold() const
{
    AV_SCOPE("ExecutionNodes::invariants_hold");
    for (const ExecutionNode &node : nodes_)
        if (!node.invariants_hold()) return false;
    return true;
}

}
