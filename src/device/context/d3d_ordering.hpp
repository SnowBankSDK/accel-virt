#ifndef AV_D3D_ORDERING_HPP
#define AV_D3D_ORDERING_HPP

#include "core/support/status.hpp"
#include "proto/context/context_capacity.hpp"

#include <stdint.h>

namespace av {

class Host;
class RingConsumer;
class Worker;

class StateWriter;

class D3dOrdering {
public:
    static constexpr uint32_t capacity = context_capacity::contexts;
    static constexpr uint32_t waiter_capacity = 32u;

    explicit D3dOrdering(Host &host);
    ~D3dOrdering();
    D3dOrdering(const D3dOrdering &) = delete;
    D3dOrdering &operator=(const D3dOrdering &) = delete;

    [[nodiscard]] Status initialize();
    void                 add(RingConsumer &ring, Worker &worker, bool orders);
    void                 remove(RingConsumer &ring);
    void                 wait_before(const RingConsumer &ring, uint64_t published_at);
    void                 settle();
    void                 progressed();
    void                 report(StateWriter &writer);

private:
    struct Member {
        RingConsumer *ring_;
        Worker       *worker_;
        bool          orders_;
    };

    bool wake_earlier(const RingConsumer *ring, uint64_t published_at);
    bool must_wait(const RingConsumer *ring, uint64_t published_at);
    uint32_t cut(const RingConsumer **rings, uint64_t *ends);
    bool     unsettled(const RingConsumer *const *rings, const uint64_t *ends, uint32_t count);
    void pause() const;
    bool enlist(void *event);
    void withdraw(void *event);

    Host    &host_;
    void    *mutex_;
    Member   members_[capacity];
    uint32_t count_;
    void    *waiters_[waiter_capacity];
    uint32_t waiting_;
    // A reader that waits its whole limit holds a guest present for a quarter of a second.
    uint64_t settles_;
    uint64_t settles_waited_;
    uint64_t settles_given_up_;
    uint64_t settling_time_;
    bool     told_given_up_;
};

}

#endif
