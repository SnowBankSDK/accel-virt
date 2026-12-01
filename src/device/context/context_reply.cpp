#include "device/context/context_reply.hpp"

#include "core/trace/function_scope.hpp"
#include "device/control/held_requests.hpp"

namespace av {

ContextReply::ContextReply() : held_(nullptr), request_(nullptr), answers_(nullptr), ticket_(HeldRequests::no_ticket)
{
    AV_SCOPE("ContextReply::ContextReply");
}

ContextReply::ContextReply(HeldRequests &held, ControlRequest &request, const StatusAnswers &answers)
    : held_(&held), request_(&request), answers_(&answers), ticket_(HeldRequests::no_ticket)
{
    AV_SCOPE("ContextReply::ContextReply");
}

Status ContextReply::hold()
{
    AV_SCOPE("ContextReply::hold");
    if (request_ == nullptr) return Status::invalid_state;
    ControlRequest &request = *request_;
    // The request lives only as long as the command that brought it; a held reply keeps the ticket instead.
    request_ = nullptr;
    return held_->hold(request, *answers_, ticket_);
}

bool ContextReply::held() const
{
    AV_SCOPE("ContextReply::held");
    return ticket_ != HeldRequests::no_ticket;
}

void ContextReply::conclude(Status status)
{
    AV_SCOPE("ContextReply::conclude");
    if (ticket_ == HeldRequests::no_ticket) return;
    const uint32_t ticket = ticket_;
    ticket_ = HeldRequests::no_ticket;
    held_->conclude(ticket, status);
}

}
