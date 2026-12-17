#ifndef AV_WAIT_EVENT_HPP
#define AV_WAIT_EVENT_HPP

#include "core/support/status.hpp"

#include <stdint.h>

namespace av {

// The event one wait for the kernel blocks on. Each wait has its own: with one event between threads, a fence of one
// wakes another, and a signal that comes after its wait gave up ends the next wait before its time.
class WaitEvent {
public:
    WaitEvent();
    ~WaitEvent();
    WaitEvent(const WaitEvent &) = delete;
    WaitEvent &operator=(const WaitEvent &) = delete;

    [[nodiscard]] bool   made() const;
    void                *handle() const;
    [[nodiscard]] Status wait(uint32_t milliseconds) const;

private:
    void *event_;
};

}

#endif
