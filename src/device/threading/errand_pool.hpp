#ifndef AV_ERRAND_POOL_HPP
#define AV_ERRAND_POOL_HPP

#include "core/support/object_pool.hpp"
#include "core/support/status.hpp"
#include "core/trace/function_scope.hpp"
#include "device/context/context_plane.hpp"
#include "device/host/host.hpp"

#include <stdint.h>

namespace av {

class ServiceThread;

// An errand that concludes itself on the service thread returns to the pool from there while the main loop may be
// handing off the next one, so the pool is only touched under its lock.
template <typename T>
class ErrandPool {
public:
    explicit ErrandPool(Host &host) : host_(host), lock_(nullptr), errands_(host)
    {
        AV_SCOPE("ErrandPool::ErrandPool");
    }
    ~ErrandPool()
    {
        AV_SCOPE("ErrandPool::~ErrandPool");
        if (lock_ != nullptr) host_.destroy_mutex(lock_);
    }
    ErrandPool(const ErrandPool &) = delete;
    ErrandPool &operator=(const ErrandPool &) = delete;

    template <typename... Arguments>
    [[nodiscard]] Status hand_off(ContextPlane &plane, ServiceThread &service, Arguments &&...arguments)
    {
        AV_SCOPE("ErrandPool::hand_off");
        host_.require_main_loop("ErrandPool::hand_off");
        if (lock_ == nullptr && host_.create_mutex(lock_) != Status::ok) {
            lock_ = nullptr;
            return Status::no_memory;
        }
        T *errand = nullptr;
        host_.lock_mutex(lock_);
        const Status created = errands_.create(errand, *this, plane, static_cast<Arguments &&>(arguments)...);
        host_.unlock_mutex(lock_);
        if (created != Status::ok) return created;
        const Status handed = plane.hand_off(*errand, service);
        if (handed != Status::ok) release(*errand);
        return handed;
    }

    void release(T &errand)
    {
        AV_SCOPE("ErrandPool::release");
        host_.lock_mutex(lock_);
        static_cast<void>(errands_.destroy(&errand));
        host_.unlock_mutex(lock_);
    }

    uint32_t live() const
    {
        AV_SCOPE("ErrandPool::live");
        if (lock_ == nullptr) return 0u;
        host_.lock_mutex(lock_);
        const uint32_t live = errands_.live();
        host_.unlock_mutex(lock_);
        return live;
    }

    bool invariants_hold() const
    {
        AV_SCOPE("ErrandPool::invariants_hold");
        if (lock_ == nullptr) return errands_.live() == 0u;
        host_.lock_mutex(lock_);
        const bool held = errands_.invariants_hold();
        host_.unlock_mutex(lock_);
        return held;
    }

private:
    Host         &host_;
    void         *lock_;
    ObjectPool<T> errands_;
};

}

#endif
