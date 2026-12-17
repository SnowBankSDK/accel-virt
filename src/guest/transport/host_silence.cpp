#include "guest/transport/host_silence.hpp"

#include "core/trace/function_scope.hpp"
#include "guest/kmt/kmt.hpp"
#include "guest/transport/host_watch.hpp"

namespace av {

HostSilence::HostSilence(Kmt &kmt, const HostWatch &watch)
    : kmt_(kmt), watch_(watch), head_(watch.head()), completed_(watch.completed()), progress_(watch.progress()),
      beat_(watch.beat()), last_moved_(0u), timing_(false)
{
    AV_SCOPE("HostSilence::HostSilence");
}

bool HostSilence::moved()
{
    AV_SCOPE("HostSilence::moved");
    const uint64_t head = watch_.head();
    const uint64_t completed = watch_.completed();
    const uint64_t progress = watch_.progress();
    const uint64_t beat = watch_.beat();
    const bool     moved = head != head_ || completed != completed_ || progress != progress_ || beat != beat_;
    head_ = head;
    completed_ = completed;
    progress_ = progress;
    beat_ = beat;
    return moved;
}

bool HostSilence::keeps_waiting()
{
    AV_SCOPE("HostSilence::keeps_waiting");
    if (watch_.faulted()) return false;
    uint64_t       frequency = 0u;
    const uint64_t now = kmt_.performance_counter(frequency);
    if (moved() || !timing_) last_moved_ = now;
    timing_ = true;
    return now - last_moved_ < frequency * longest_seconds;
}

}
