#ifndef AV_MAIN_LOOP_CALL_HPP
#define AV_MAIN_LOOP_CALL_HPP

#include "core/support/status.hpp"
#include "device/host/host.hpp"

namespace av {

// A routine its owner has on the host's main loop, for as long as the owner keeps it open. A thread schedules it; the
// main loop runs it once. Closing it, on the main loop, withdraws a run still owed: the routine never runs on an
// owner that has gone. schedule() and close() are not ordered by this class: an owner whose threads schedule takes
// the lock it stops them under around both.
class MainLoopCall {
public:
    explicit MainLoopCall(Host &host);
    ~MainLoopCall();

    MainLoopCall(const MainLoopCall &) = delete;
    MainLoopCall &operator=(const MainLoopCall &) = delete;

    [[nodiscard]] Status open(HostRoutine routine, void *context);
    void                 schedule();
    void                 close();
    bool                 opened() const;

private:
    Host &host_;
    void *call_;
};

}

#endif
