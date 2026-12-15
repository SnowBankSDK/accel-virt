#include "device/context/batch_times.hpp"

#include "core/trace/function_scope.hpp"
#include "core/trace/state_writer.hpp"

namespace av {

BatchTimes::BatchTimes()
    : timed_{}, total_{}, worst_{}, over_one_{}, over_three_{}, slow_ended_{}, slow_took_{}, slow_size_{}, slow_phase_{},
      slow_count_(0u)
{
    AV_SCOPE("BatchTimes::BatchTimes");
}

void BatchTimes::took(Phase phase, uint64_t nanoseconds)
{
    AV_SCOPE("BatchTimes::took");
    const uint32_t at = static_cast<uint32_t>(phase);
    if (at >= phases) return;
    __atomic_fetch_add(&timed_[at], 1u, __ATOMIC_RELAXED);
    __atomic_fetch_add(&total_[at], nanoseconds, __ATOMIC_RELAXED);
    if (nanoseconds > __atomic_load_n(&worst_[at], __ATOMIC_RELAXED)) __atomic_store_n(&worst_[at], nanoseconds, __ATOMIC_RELAXED);
    if (nanoseconds > a_millisecond) __atomic_fetch_add(&over_one_[at], 1u, __ATOMIC_RELAXED);
    if (nanoseconds > 3u * a_millisecond) __atomic_fetch_add(&over_three_[at], 1u, __ATOMIC_RELAXED);
}

void BatchTimes::took(Phase phase, uint64_t nanoseconds, uint64_t ended_at, uint64_t size)
{
    AV_SCOPE("BatchTimes::took");
    took(phase, nanoseconds);
    if (static_cast<uint32_t>(phase) >= phases || nanoseconds <= 3u * a_millisecond) return;
    const uint64_t count = __atomic_load_n(&slow_count_, __ATOMIC_RELAXED);
    const uint32_t slot = static_cast<uint32_t>(count % kept);
    slow_ended_[slot] = ended_at;
    slow_took_[slot] = nanoseconds;
    slow_size_[slot] = size;
    slow_phase_[slot] = static_cast<uint32_t>(phase);
    __atomic_store_n(&slow_count_, count + 1u, __ATOMIC_RELEASE);
}

void BatchTimes::report(StateWriter &writer) const
{
    AV_SCOPE("BatchTimes::report");
    const char *const names[phases] = {"ordering", "running", "gpu"};
    for (uint32_t at = 0u; at < phases; at++) {
        if (__atomic_load_n(&timed_[at], __ATOMIC_RELAXED) == 0u) continue;
        writer.open(names[at], 0u);
        writer.number("timed", __atomic_load_n(&timed_[at], __ATOMIC_RELAXED));
        writer.number("total_microseconds", __atomic_load_n(&total_[at], __ATOMIC_RELAXED) / 1000u);
        writer.number("worst_microseconds", __atomic_load_n(&worst_[at], __ATOMIC_RELAXED) / 1000u);
        writer.number("over_one_millisecond", __atomic_load_n(&over_one_[at], __ATOMIC_RELAXED));
        writer.number("over_three_milliseconds", __atomic_load_n(&over_three_[at], __ATOMIC_RELAXED));
        writer.close();
    }
    const uint64_t count = __atomic_load_n(&slow_count_, __ATOMIC_ACQUIRE);
    for (uint64_t entry = count > kept ? count - kept : 0u; entry < count; entry++) {
        const uint32_t slot = static_cast<uint32_t>(entry % kept);
        writer.open("slow", entry);
        writer.text("phase", names[slow_phase_[slot] % phases]);
        writer.number("ended_microseconds", slow_ended_[slot] / 1000u);
        writer.number("took_microseconds", slow_took_[slot] / 1000u);
        writer.number("bytes", slow_size_[slot]);
        writer.close();
    }
}

}
