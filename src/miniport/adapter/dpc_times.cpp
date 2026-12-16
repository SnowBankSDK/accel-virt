#include "miniport/adapter/dpc_times.hpp"

#include "core/trace/state_writer.hpp"
#include "core/trace/function_scope.hpp"

namespace av {

DpcTimes::DpcTimes(Platform &platform)
    : platform_(platform), runs_(0u), waited_(0u), waited_worst_(0u), waited_over_a_millisecond_(0u), took_(0u),
      took_worst_(0u), took_over_a_millisecond_(0u)
{
    AV_SCOPE("DpcTimes::DpcTimes");
}

void DpcTimes::ran(uint64_t asked, uint64_t entered, uint64_t left)
{
    AV_SCOPE("DpcTimes::ran");
    platform_.require_irql_at_most(Irql::dispatch, "DpcTimes::ran");
    const uint64_t waited = entered > asked ? entered - asked : 0u;
    const uint64_t took = left > entered ? left - entered : 0u;
    static_cast<void>(platform_.add_atomic(runs_, 1u));
    static_cast<void>(platform_.add_atomic(waited_, waited));
    static_cast<void>(platform_.add_atomic(took_, took));
    if (waited > platform_.load_atomic(waited_worst_)) platform_.store_atomic(waited_worst_, waited);
    if (took > platform_.load_atomic(took_worst_)) platform_.store_atomic(took_worst_, took);
    if (waited > a_millisecond) static_cast<void>(platform_.add_atomic(waited_over_a_millisecond_, 1u));
    if (took > a_millisecond) static_cast<void>(platform_.add_atomic(took_over_a_millisecond_, 1u));
}

void DpcTimes::report(StateWriter &writer)
{
    AV_SCOPE("DpcTimes::report");
    platform_.require_irql_at_most(Irql::dispatch, "DpcTimes::report");
    writer.open("dpc_times", 0u);
    writer.number("runs", platform_.load_atomic(runs_));
    writer.number("waited", platform_.load_atomic(waited_));
    writer.number("waited_worst", platform_.load_atomic(waited_worst_));
    writer.number("waited_over_a_millisecond", platform_.load_atomic(waited_over_a_millisecond_));
    writer.number("took", platform_.load_atomic(took_));
    writer.number("took_worst", platform_.load_atomic(took_worst_));
    writer.number("took_over_a_millisecond", platform_.load_atomic(took_over_a_millisecond_));
    writer.close();
}

}
