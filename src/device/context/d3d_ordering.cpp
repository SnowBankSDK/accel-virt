#include "device/context/d3d_ordering.hpp"

#include "core/trace/function_scope.hpp"
#include "core/trace/state_writer.hpp"
#include "device/host/host.hpp"
#include "device/context/ring_consumer.hpp"
#include "device/threading/worker.hpp"

#include <time.h>

namespace av {

namespace {

constexpr long     pause_nanoseconds = 20000;
constexpr uint32_t most_pauses = 1000;
constexpr uint64_t settling_nanoseconds = 250000000u;

}

D3dOrdering::D3dOrdering(Host &host) : host_(host), mutex_(nullptr), members_{}, count_(0u), waiters_{}, waiting_(0u), settles_(0u),
      settles_waited_(0u), settles_given_up_(0u), settling_time_(0u), told_given_up_(false)
{
    AV_SCOPE("D3dOrdering::D3dOrdering");
}

D3dOrdering::~D3dOrdering()
{
    AV_SCOPE("D3dOrdering::~D3dOrdering");
    if (mutex_ != nullptr) host_.destroy_mutex(mutex_);
}

Status D3dOrdering::initialize()
{
    AV_SCOPE("D3dOrdering::initialize");
    return mutex_ != nullptr ? Status::ok : host_.create_mutex(mutex_);
}

void D3dOrdering::add(RingConsumer &ring, Worker &worker, bool orders)
{
    AV_SCOPE("D3dOrdering::add");
    if (mutex_ == nullptr) return;
    host_.lock_mutex(mutex_);
    if (count_ < capacity) members_[count_++] = Member{&ring, &worker, orders};
    host_.unlock_mutex(mutex_);
}

void D3dOrdering::remove(RingConsumer &ring)
{
    AV_SCOPE("D3dOrdering::remove");
    if (mutex_ == nullptr) return;
    host_.lock_mutex(mutex_);
    for (uint32_t index = 0u; index < count_; index++) {
        if (members_[index].ring_ != &ring) continue;
        members_[index] = members_[--count_];
        members_[count_] = Member{nullptr, nullptr, false};
        break;
    }
    host_.unlock_mutex(mutex_);
    progressed();
}

bool D3dOrdering::wake_earlier(const RingConsumer *ring, uint64_t published_at)
{
    AV_SCOPE("D3dOrdering::wake_earlier");
    bool pending = false;
    for (uint32_t index = 0u; index < count_; index++) {
        const Member &member = members_[index];
        if (member.ring_ == ring || !member.orders_ || member.ring_->earliest_pending() >= published_at) continue;
        member.worker_->wake();
        pending = true;
    }
    return pending;
}

void D3dOrdering::pause() const
{
    AV_SCOPE("D3dOrdering::pause");
    const timespec wait = {0, pause_nanoseconds};
    nanosleep(&wait, nullptr);
}

bool D3dOrdering::must_wait(const RingConsumer *ring, uint64_t published_at)
{
    AV_SCOPE("D3dOrdering::must_wait");
    host_.lock_mutex(mutex_);
    const bool pending = wake_earlier(ring, published_at);
    host_.unlock_mutex(mutex_);
    return pending;
}

void D3dOrdering::wait_before(const RingConsumer &ring, uint64_t published_at)
{
    AV_SCOPE("D3dOrdering::wait_before");
    if (mutex_ == nullptr || published_at == 0u) return;
    for (uint32_t pauses = 0u; pauses < most_pauses && must_wait(&ring, published_at); pauses++) pause();
}

uint32_t D3dOrdering::cut(const RingConsumer **rings, uint64_t *ends)
{
    AV_SCOPE("D3dOrdering::cut");
    host_.lock_mutex(mutex_);
    for (uint32_t index = 0u; index < count_; index++) {
        rings[index] = members_[index].ring_;
        ends[index] = members_[index].ring_->published_end();
    }
    const uint32_t count = count_;
    host_.unlock_mutex(mutex_);
    return count;
}

bool D3dOrdering::unsettled(const RingConsumer *const *rings, const uint64_t *ends, uint32_t count)
{
    AV_SCOPE("D3dOrdering::unsettled");
    bool pending = false;
    host_.lock_mutex(mutex_);
    for (uint32_t index = 0u; index < count_; index++) {
        const Member &member = members_[index];
        for (uint32_t named = 0u; named < count; named++) {
            if (rings[named] != member.ring_ || member.ring_->consumed_to(ends[named])) continue;
            member.worker_->wake();
            pending = true;
        }
    }
    host_.unlock_mutex(mutex_);
    return pending;
}

bool D3dOrdering::enlist(void *event)
{
    AV_SCOPE("D3dOrdering::enlist");
    host_.lock_mutex(mutex_);
    const bool room = waiting_ < waiter_capacity;
    if (room) {
        waiters_[waiting_] = event;
        __atomic_store_n(&waiting_, waiting_ + 1u, __ATOMIC_SEQ_CST);
    }
    host_.unlock_mutex(mutex_);
    return room;
}

void D3dOrdering::withdraw(void *event)
{
    AV_SCOPE("D3dOrdering::withdraw");
    host_.lock_mutex(mutex_);
    for (uint32_t index = 0u; index < waiting_; index++) {
        if (waiters_[index] != event) continue;
        waiters_[index] = waiters_[waiting_ - 1u];
        waiters_[waiting_ - 1u] = nullptr;
        __atomic_store_n(&waiting_, waiting_ - 1u, __ATOMIC_SEQ_CST);
        break;
    }
    host_.unlock_mutex(mutex_);
}

void D3dOrdering::progressed()
{
    AV_SCOPE("D3dOrdering::progressed");
    if (mutex_ == nullptr || __atomic_load_n(&waiting_, __ATOMIC_SEQ_CST) == 0u) return;
    host_.lock_mutex(mutex_);
    for (uint32_t index = 0u; index < waiting_; index++) host_.signal_event(waiters_[index]);
    host_.unlock_mutex(mutex_);
}

void D3dOrdering::settle()
{
    AV_SCOPE("D3dOrdering::settle");
    if (mutex_ == nullptr) return;
    const RingConsumer *rings[capacity] = {};
    uint64_t            ends[capacity] = {};
    const uint32_t      count = cut(rings, ends);
    __atomic_fetch_add(&settles_, 1u, __ATOMIC_RELAXED);
    if (count == 0u || !unsettled(rings, ends, count)) return;
    void *event = nullptr;
    if (host_.create_event(event) != Status::ok) return;
    if (enlist(event)) {
        const uint64_t began = host_.monotonic_nanoseconds();
        const uint64_t deadline = began + settling_nanoseconds;
        while (unsettled(rings, ends, count) && host_.wait_event_until(event, deadline)) {}
        withdraw(event);
        __atomic_fetch_add(&settles_waited_, 1u, __ATOMIC_RELAXED);
        __atomic_fetch_add(&settling_time_, host_.monotonic_nanoseconds() - began, __ATOMIC_RELAXED);
        if (unsettled(rings, ends, count)) {
            __atomic_fetch_add(&settles_given_up_, 1u, __ATOMIC_RELAXED);
            if (!__atomic_exchange_n(&told_given_up_, true, __ATOMIC_RELAXED))
                host_.log("virtio-gpu-av: a display read waited a quarter of a second for a Direct3D ring and read the "
                          "surface before the ring had run what was published before the read");
        }
    }
    host_.destroy_event(event);
}

void D3dOrdering::report(StateWriter &writer)
{
    AV_SCOPE("D3dOrdering::report");
    if (__atomic_load_n(&settles_, __ATOMIC_RELAXED) == 0u) return;
    writer.open("settling", 0u);
    writer.number("settles", __atomic_load_n(&settles_, __ATOMIC_RELAXED));
    writer.number("waited", __atomic_load_n(&settles_waited_, __ATOMIC_RELAXED));
    writer.number("given_up", __atomic_load_n(&settles_given_up_, __ATOMIC_RELAXED));
    writer.number("waited_microseconds", __atomic_load_n(&settling_time_, __ATOMIC_RELAXED) / 1000u);
    writer.close();
}

}
