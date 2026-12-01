#ifndef AV_SHARED_THREAD_LOCK_HPP
#define AV_SHARED_THREAD_LOCK_HPP

#include "core/platform/thread_lock.hpp"

namespace av {

class SharedThreadLock : public ThreadLock {
public:
    virtual void acquire_shared() = 0;
    virtual void release_shared() = 0;

protected:
    SharedThreadLock() = default;
    ~SharedThreadLock() = default;
};

}

#endif
