#ifndef AV_CL_EVENT_REGISTRATION_HPP
#define AV_CL_EVENT_REGISTRATION_HPP

#include <stdint.h>

namespace av {

class ClEventSignals;

struct ClEventRegistrationProbe;

// One clSetEventCallback the executor made: the host driver holds it as the callback's user data from the
// registration until the callback runs, and only then is it free for another. The session it signals is its
// generation, which a session that ends takes away (0 signals nobody) while the host still holds it.
class ClEventRegistration {
public:
    ClEventRegistration();

    void               bind(ClEventSignals &owner);
    void               arm(uint64_t generation);
    [[nodiscard]] bool retire();
    [[nodiscard]] bool disarm();
    bool               lent() const;
    uint64_t           generation() const;

    void completed();

    bool invariants_hold() const;

private:
    friend struct ClEventRegistrationProbe;

    ClEventSignals *owner_;
    uint64_t        generation_;
    bool            lent_;
};

}

#endif
