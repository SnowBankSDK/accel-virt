#ifndef AV_CONTEXT_REPLY_HPP
#define AV_CONTEXT_REPLY_HPP

#include "core/support/status.hpp"

#include <stdint.h>

namespace av {

class ControlRequest;
class HeldRequests;
class StatusAnswers;

class ContextReply {
public:
    ContextReply();
    ContextReply(HeldRequests &held, ControlRequest &request, const StatusAnswers &answers);

    [[nodiscard]] Status hold();
    bool                 held() const;
    void                 conclude(Status status);

private:
    HeldRequests        *held_;
    ControlRequest      *request_;
    const StatusAnswers *answers_;
    uint32_t             ticket_;
};

}

#endif
