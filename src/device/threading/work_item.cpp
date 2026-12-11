#include "device/threading/work_item.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

WorkItem::WorkItem() : work_(nullptr), completion_(nullptr), context_(nullptr)
{
    AV_SCOPE("WorkItem::WorkItem");
}

WorkItem::WorkItem(HostRoutine work, HostRoutine completion, void *context)
    : work_(work), completion_(completion), context_(context)
    {
        AV_SCOPE("WorkItem::WorkItem");
    }

void WorkItem::run() const
{
    AV_SCOPE("WorkItem::run");
    work_(context_);
}

bool WorkItem::completes() const
{
    AV_SCOPE("WorkItem::completes");
    return completion_ != nullptr;
}

// On the main loop, by the worker that ran the item or gave it up.
void WorkItem::complete() const
{
    AV_SCOPE("WorkItem::complete");
    if (completion_ != nullptr) completion_(context_);
}

}
