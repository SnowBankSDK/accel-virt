#include "um/d3d/kernel_lane.hpp"

#include "core/log/keyed_log.hpp"
#include "core/log/log_line.hpp"
#include "core/platform/block_source.hpp"
#include "core/platform/thread_lock_hold.hpp"
#include "core/trace/function_scope.hpp"
#include "proto/context/sub_api.hpp"
#include "um/d3d/d3d_session.hpp"

namespace av::d3d {

KernelLane::KernelLane(const D3DDDI_DEVICECALLBACKS &kernel, HANDLE device, HANDLE context, D3dSession &session,
                       KeyedLog &lines)
    : kernel_(kernel), device_(device), context_(context), session_(session), lines_(lines), transport_(),
      arena_(), stream_(), staging_(nullptr), batch_(nullptr), written_(0u), declared_(0u), refused_(0u), tried_(false)
{
    AV_SCOPE("KernelLane::KernelLane");
}

KernelLane::~KernelLane()
{
    AV_SCOPE("KernelLane::~KernelLane");
    if (!opened()) {
        close();
        return;
    }
    if (refused_ != 0u)
        LogLine(lines_)
            .text("a lane declared ")
            .number(declared_)
            .text(" presented allocations written; the kernel refused ")
            .number(refused_)
            .write();
    uint64_t newest = 0u;
    {
        const ThreadLockHold held(session_.lock());
        static_cast<void>(stream_.object().flush());
        newest = transport_.object().published_fence();
    }
    if (!transport_.object().faulted() && !transport_.object().host_faulted())
        static_cast<void>(transport_.object().await_gpu(newest));
    const ThreadLockHold held(session_.lock());
    close();
}

bool KernelLane::open()
{
    AV_SCOPE("KernelLane::open");
    const ThreadLockHold held(session_.lock());
    if (tried_) return opened();
    tried_ = true;
    if (context_ == nullptr) return false;
    BlockSource &memory = session_.memory();
    staging_ = static_cast<uint8_t *>(memory.allocate(staging_bytes, Pool::paged));
    batch_ = static_cast<uint8_t *>(memory.allocate(batch_bytes, Pool::paged));
    if (staging_ == nullptr || batch_ == nullptr) {
        close();
        lines_.once("a context's work stays on its session's ring: no memory for its own lane");
        return false;
    }
    static_cast<void>(transport_.construct(session_.connection(), memory, SubApi::d3d, ring_order, reply_bytes,
                                           staging_, staging_bytes));
    const Status laned = transport_.object().initialize_lane(session_.transport(), *this);
    if (laned != Status::ok) {
        close();
        if (lines_.first("a context with no lane of its own", static_cast<int64_t>(laned)))
            LogLine(lines_)
                .text("a context's work stays on its session's ring: no lane of its own, status ")
                .number(static_cast<uint32_t>(laned))
                .write();
        return false;
    }
    KmtBlobArena *const shared = session_.arena();
    if (shared != nullptr) {
        static_cast<void>(arena_.construct(session_.connection(), transport_.object(), session_.log(), *shared));
        if (arena_.object().open_small(arena_bytes) != Status::ok) {
            arena_.destroy();
            lines_.once("a lane has no blob arena of its own: its bulk data crosses inline");
        }
    }
    transport_.object().hold_in(batch_, batch_bytes);
    static_cast<void>(stream_.construct(transport_.object()));
    stream_.object().speak_with(session_.select_command(), session_.flush_command());
    session_.shared_memory().join(*this);
    return true;
}

void KernelLane::close()
{
    AV_SCOPE("KernelLane::close");
    if (stream_.constructed()) session_.shared_memory().leave(*this);
    stream_.destroy();
    if (arena_.constructed()) {
        const bool lost = transport_.object().faulted() || transport_.object().host_faulted();
        static_cast<void>(lost ? arena_.object().abandon() : arena_.object().close());
        arena_.destroy();
    }
    transport_.destroy();
    BlockSource &memory = session_.memory();
    if (staging_ != nullptr) memory.release(staging_);
    if (batch_ != nullptr) memory.release(batch_);
    staging_ = nullptr;
    batch_ = nullptr;
}

bool KernelLane::opened() const
{
    AV_SCOPE("KernelLane::opened");
    return stream_.constructed();
}

D3dCommandStream &KernelLane::stream()
{
    AV_SCOPE("KernelLane::stream");
    return stream_.object();
}

bool KernelLane::ran(uint64_t fence) const
{
    AV_SCOPE("KernelLane::ran");
    return !opened() || transport_.object().faulted() || transport_.object().gpu_completed() >= fence;
}

void KernelLane::publish(uint64_t fence)
{
    AV_SCOPE("KernelLane::publish");
    if (opened() && transport_.object().published_fence() < fence) static_cast<void>(stream_.object().flush());
}

uint64_t KernelLane::covering() const
{
    AV_SCOPE("KernelLane::covering");
    return opened() ? transport_.object().covering_fence() : 0u;
}

uint64_t KernelLane::newest() const
{
    AV_SCOPE("KernelLane::newest");
    return opened() ? transport_.object().published_fence() : 0u;
}

void KernelLane::writing(D3DKMT_HANDLE allocation)
{
    AV_SCOPE("KernelLane::writing");
    written_ = allocation;
}

Status KernelLane::release(const uint8_t *record, uint32_t size)
{
    AV_SCOPE("KernelLane::release");
    D3DDDICB_SUBMITCOMMAND submit = {};
    submit.Commands = transport_.object().marker_address();
    submit.CommandLength = sizeof(uint64_t);
    submit.BroadcastContextCount = 1u;
    submit.BroadcastContext[0] = context_;
    if (written_ != 0u) {
        submit.NumPrimaries = 1u;
        submit.WrittenPrimaries[0] = written_;
    }
    submit.pPrivateDriverData = const_cast<uint8_t *>(record);
    submit.PrivateDriverDataSize = size;
    const HRESULT submitted = kernel_.pfnSubmitCommandCb(device_, &submit);
    if (written_ != 0u) declared_++;
    if (SUCCEEDED(submitted)) return Status::ok;
    if (submit.NumPrimaries != 0u) {
        refused_++;
        if (lines_.first("a lane's batch that writes a primary", submitted))
            LogLine(lines_)
                .text("the kernel refused a lane's batch that writes primary ")
                .hex(written_, 8u)
                .text(" (")
                .hex(static_cast<uint32_t>(submitted), 8u)
                .text("); it goes without the primary")
                .write();
        submit.NumPrimaries = 0u;
        submit.WrittenPrimaries[0] = 0u;
        if (SUCCEEDED(kernel_.pfnSubmitCommandCb(device_, &submit))) return Status::ok;
    }
    lines_.once("the kernel refused the packet that releases a lane's batch");
    return Status::invalid_state;
}

void KernelLane::waited_long()
{
    AV_SCOPE("KernelLane::waited_long");
    lines_.once("a call waited several seconds for a lane's batch: it may be held behind a wait on its context that "
                "only the application's own thread satisfies later");
}

}
