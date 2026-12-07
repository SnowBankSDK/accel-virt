#include "icd/vulkan/semaphore_wait_probe.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/generated/vulkan/vk_dispatch_client.h"

namespace av::icd {

SemaphoreWaitProbe::SemaphoreWaitProbe(ClientTransport &wire, vkproto::HandleTranslation &handles, Kmt &kmt,
                                       VkDevice device, const VkSemaphoreWaitInfo *info)
    : wire_(wire), handles_(handles), polls_(kmt), device_(device), info_(info), result_(VK_TIMEOUT)
{
    AV_SCOPE("SemaphoreWaitProbe::SemaphoreWaitProbe");
}

// The host is only asked whether the values are reached, never made to block: the call holds the transport, which
// every other thread of the process needs, the one that would signal the semaphore among them.
bool SemaphoreWaitProbe::ask(uint64_t)
{
    AV_SCOPE("SemaphoreWaitProbe::ask");
    result_ = vkproto::av_vkWaitSemaphores(wire_, handles_, device_, info_, 0u);
    return result_ != VK_TIMEOUT;
}

void SemaphoreWaitProbe::pause(uint64_t)
{
    AV_SCOPE("SemaphoreWaitProbe::pause");
    polls_.between();
}

VkResult SemaphoreWaitProbe::result() const
{
    AV_SCOPE("SemaphoreWaitProbe::result");
    return result_;
}

}
