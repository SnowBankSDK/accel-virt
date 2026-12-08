#ifndef AV_CL_GUEST_QUEUE_WAIT_HPP
#define AV_CL_GUEST_QUEUE_WAIT_HPP

#include <CL/cl.h>

namespace av {

class ClQueueWait;
class ClUserEvents;

// Waits on the session's thread for an event of a queue the guest feeds. Such a queue may stand behind a user event
// only a later command of this same session sets, and that command waits behind the wait: so the wait lasts as long
// as the GPU alone holds the event back, and ends unreached once it has run a window while a user event is unset.
class ClGuestQueueWait {
public:
    ClGuestQueueWait(ClQueueWait &wait, const ClUserEvents &gates);
    ClGuestQueueWait(const ClGuestQueueWait &) = delete;
    ClGuestQueueWait &operator=(const ClGuestQueueWait &) = delete;

    [[nodiscard]] bool reached(cl_event event);

private:
    ClQueueWait        &wait_;
    const ClUserEvents &gates_;
};

}

#endif
