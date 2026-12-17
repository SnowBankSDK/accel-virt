#include "guest/transport/host_watch.hpp"

#include "core/trace/function_scope.hpp"
#include "guest/transport/transport_ring.hpp"
#include "proto/submission/fence_page.hpp"

namespace av {

namespace {
constexpr uint32_t flags_at = 4u;
constexpr uint32_t completed_at = 8u;
constexpr uint32_t progress_at = 16u;
constexpr uint32_t fault_code_at = 24u;
constexpr uint32_t faulted_flag = 1u;
}

HostWatch::HostWatch(const TransportRing &ring) : ring_(ring), page_(nullptr)
{
    AV_SCOPE("HostWatch::HostWatch");
}

void HostWatch::read_page(const uint8_t *page)
{
    AV_SCOPE("HostWatch::read_page");
    page_ = page;
}

bool HostWatch::reads_page() const
{
    AV_SCOPE("HostWatch::reads_page");
    return page_ != nullptr;
}

uint64_t HostWatch::word(uint32_t offset) const
{
    AV_SCOPE("HostWatch::word");
    if (page_ == nullptr) return 0u;
    return __atomic_load_n(reinterpret_cast<const uint64_t *>(page_ + offset), __ATOMIC_ACQUIRE);
}

uint64_t HostWatch::completed() const
{
    AV_SCOPE("HostWatch::completed");
    return word(completed_at);
}

bool HostWatch::faulted() const
{
    AV_SCOPE("HostWatch::faulted");
    return faulted_by_host() || ring_.lost_code() != 0u;
}

bool HostWatch::faulted_by_host() const
{
    AV_SCOPE("HostWatch::faulted_by_host");
    if (page_ == nullptr) return false;
    return (__atomic_load_n(reinterpret_cast<const uint32_t *>(page_ + flags_at), __ATOMIC_ACQUIRE) & faulted_flag) !=
           0u;
}

uint32_t HostWatch::fault_code() const
{
    AV_SCOPE("HostWatch::fault_code");
    if (!faulted_by_host()) return ring_.lost_code();
    return __atomic_load_n(reinterpret_cast<const uint32_t *>(page_ + fault_code_at), __ATOMIC_ACQUIRE);
}

uint64_t HostWatch::head() const
{
    AV_SCOPE("HostWatch::head");
    return ring_.head();
}

uint64_t HostWatch::progress() const
{
    AV_SCOPE("HostWatch::progress");
    return word(progress_at);
}

uint64_t HostWatch::beat() const
{
    AV_SCOPE("HostWatch::beat");
    return word(FencePage::beat_at);
}

}
