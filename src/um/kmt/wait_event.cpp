#include "um/kmt/wait_event.hpp"

#include "core/trace/function_scope.hpp"

#include <windows.h>

namespace av {

WaitEvent::WaitEvent() : event_(CreateEventW(nullptr, FALSE, FALSE, nullptr))
{
    AV_SCOPE("WaitEvent::WaitEvent");
}

WaitEvent::~WaitEvent()
{
    AV_SCOPE("WaitEvent::~WaitEvent");
    if (event_ != nullptr) static_cast<void>(CloseHandle(event_));
}

bool WaitEvent::made() const
{
    AV_SCOPE("WaitEvent::made");
    return event_ != nullptr;
}

void *WaitEvent::handle() const
{
    AV_SCOPE("WaitEvent::handle");
    return event_;
}

Status WaitEvent::wait(uint32_t milliseconds) const
{
    AV_SCOPE("WaitEvent::wait");
    const DWORD answered = WaitForSingleObject(event_, milliseconds);
    if (answered == WAIT_OBJECT_0) return Status::ok;
    return answered == WAIT_TIMEOUT ? Status::timed_out : Status::invalid_state;
}

}
