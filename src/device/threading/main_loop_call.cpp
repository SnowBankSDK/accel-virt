#include "device/threading/main_loop_call.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

MainLoopCall::MainLoopCall(Host &host) : host_(host), call_(nullptr)
{
    AV_SCOPE("MainLoopCall::MainLoopCall");
}

MainLoopCall::~MainLoopCall()
{
    AV_SCOPE("MainLoopCall::~MainLoopCall");
    close();
}

Status MainLoopCall::open(HostRoutine routine, void *context)
{
    AV_SCOPE("MainLoopCall::open");
    if (call_ != nullptr) return Status::invalid_state;
    return host_.create_main_loop_call(routine, context, call_);
}

void MainLoopCall::schedule()
{
    AV_SCOPE("MainLoopCall::schedule");
    if (call_ != nullptr) host_.schedule_main_loop_call(call_);
}

void MainLoopCall::close()
{
    AV_SCOPE("MainLoopCall::close");
    if (call_ == nullptr) return;
    host_.destroy_main_loop_call(call_);
    call_ = nullptr;
}

bool MainLoopCall::opened() const
{
    AV_SCOPE("MainLoopCall::opened");
    return call_ != nullptr;
}

}
