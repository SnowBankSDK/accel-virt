#ifndef AV_EVENT_STORAGE_HPP
#define AV_EVENT_STORAGE_HPP

#include "core/support/status.hpp"

#include <stddef.h>

namespace av {

class EventStorage {
public:
    EventStorage() = default;
    EventStorage(const EventStorage &) = delete;
    EventStorage &operator=(const EventStorage &) = delete;

    [[nodiscard]] virtual Status reserve(size_t offset, size_t bytes) = 0;

protected:
    ~EventStorage() = default;
};

}

#endif
