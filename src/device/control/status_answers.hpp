#ifndef AV_STATUS_ANSWERS_HPP
#define AV_STATUS_ANSWERS_HPP

#include "core/support/status.hpp"

#include <stdint.h>

namespace av {

class StatusAnswers {
public:
    StatusAnswers();
    explicit StatusAnswers(uint32_t otherwise);

    StatusAnswers &when(Status status, uint32_t type);
    uint32_t       answer(Status status) const;

private:
    static constexpr uint32_t statuses = static_cast<uint32_t>(Status::malformed) + 1u;

    uint32_t types_[statuses];
    uint32_t otherwise_;
};

}

#endif
