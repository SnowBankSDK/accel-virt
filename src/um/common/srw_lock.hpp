#ifndef AV_UM_SRW_LOCK_HPP
#define AV_UM_SRW_LOCK_HPP

#include "core/platform/shared_thread_lock.hpp"

namespace av {

class SrwLock final : public SharedThreadLock {
public:
    SrwLock();
    SrwLock(const SrwLock &) = delete;
    SrwLock &operator=(const SrwLock &) = delete;

    void acquire() override;
    bool try_acquire() override;
    void release() override;
    void acquire_shared() override;
    void release_shared() override;

private:
    void *lock_;
};

}

#endif
