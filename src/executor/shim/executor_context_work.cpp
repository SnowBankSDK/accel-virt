#include "executor/shim/executor_context_work.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/shim/d3d_headers.hpp"

namespace av {

ExecutorContextWork::ExecutorContextWork() : context_(nullptr), lifted_(nullptr), value_(0), depth_(0u)
{
    AV_SCOPE("ExecutorContextWork::ExecutorContextWork");
}

ExecutorContextWork::~ExecutorContextWork()
{
    AV_SCOPE("ExecutorContextWork::~ExecutorContextWork");
    while (depth_ != 0u) end();
}

// The context is held until end(), so the predicate goes back into the state it came from even if the device is made
// again meanwhile.
void ExecutorContextWork::begin(ID3D11DeviceContext4 *context)
{
    AV_SCOPE("ExecutorContextWork::begin");
    if (depth_++ != 0u || context == nullptr) return;
    BOOL value = FALSE;
    context->GetPredication(&lifted_, &value);
    if (lifted_ == nullptr) return;
    context->AddRef();
    context_ = context;
    value_ = static_cast<int32_t>(value);
    context->SetPredication(nullptr, FALSE);
}

void ExecutorContextWork::end()
{
    AV_SCOPE("ExecutorContextWork::end");
    if (depth_ == 0u || --depth_ != 0u || lifted_ == nullptr) return;
    context_->SetPredication(lifted_, static_cast<BOOL>(value_));
    lifted_->Release();
    context_->Release();
    lifted_ = nullptr;
    context_ = nullptr;
}

}
