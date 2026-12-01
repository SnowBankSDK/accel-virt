#include "device/control/status_answers.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

StatusAnswers::StatusAnswers() : StatusAnswers(0u)
{
    AV_SCOPE("StatusAnswers::StatusAnswers");
}

StatusAnswers::StatusAnswers(uint32_t otherwise) : types_{}, otherwise_(otherwise)
{
    AV_SCOPE("StatusAnswers::StatusAnswers");
    for (uint32_t &type : types_) type = otherwise;
}

StatusAnswers &StatusAnswers::when(Status status, uint32_t type)
{
    AV_SCOPE("StatusAnswers::when");
    const uint32_t index = static_cast<uint32_t>(status);
    if (index < statuses) types_[index] = type;
    return *this;
}

uint32_t StatusAnswers::answer(Status status) const
{
    AV_SCOPE("StatusAnswers::answer");
    const uint32_t index = static_cast<uint32_t>(status);
    return index < statuses ? types_[index] : otherwise_;
}

}
