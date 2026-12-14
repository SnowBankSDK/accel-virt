#include "guest/transport/batch_mark.hpp"

#include "core/trace/function_scope.hpp"
#include "guest/kmt/kmt.hpp"
#include "guest/transport/host_watch.hpp"

namespace av {

BatchMark::BatchMark() : device_(0u), context_(0u), progress_fence_(0u), fence_(0u), watch_(nullptr)
{
    AV_SCOPE("BatchMark::BatchMark");
}

BatchMark::BatchMark(uint32_t device, uint32_t context, uint32_t progress_fence, uint64_t fence,
                     const HostWatch *watch)
    : device_(device), context_(context), progress_fence_(progress_fence), fence_(fence), watch_(watch)
{
    AV_SCOPE("BatchMark::BatchMark");
}

bool BatchMark::waitable() const
{
    AV_SCOPE("BatchMark::waitable");
    return device_ != 0u && context_ != 0u && fence_ != 0u;
}

uint64_t BatchMark::fence() const
{
    AV_SCOPE("BatchMark::fence");
    return fence_;
}

// A batch released by packet never enters the kernel context's queue, so a kernel wait on that context returns at
// once: where the host publishes the fence it finished, only that says the batch is done.
bool BatchMark::finished() const
{
    AV_SCOPE("BatchMark::finished");
    return watch_ == nullptr || !watch_->reads_page() || watch_->completed() >= fence_;
}

bool BatchMark::lost() const
{
    AV_SCOPE("BatchMark::lost");
    return watch_ != nullptr && watch_->faulted();
}

Status BatchMark::wait(Kmt &kmt) const
{
    AV_SCOPE("BatchMark::wait");
    if (!waitable()) return Status::invalid_state;
    return progress_fence_ != 0u ? kmt.wait_for_hw_queue(device_, progress_fence_, fence_)
                                 : kmt.wait_for_context(device_, context_);
}

}
