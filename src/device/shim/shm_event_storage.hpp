#ifndef AV_SHM_EVENT_STORAGE_HPP
#define AV_SHM_EVENT_STORAGE_HPP

#include "core/support/status.hpp"
#include "core/trace/event_storage.hpp"

#include <stddef.h>

namespace av {

class ShmEventStorage final : public EventStorage {
public:
    explicit ShmEventStorage(size_t budget);

    void                 back_with(int file);
    [[nodiscard]] Status reserve(size_t offset, size_t bytes) override;

private:
    size_t budget_;
    size_t taken_;
    int    file_;
};

}

#endif
