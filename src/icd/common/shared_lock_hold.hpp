#ifndef AV_ICD_SHARED_LOCK_HOLD_HPP
#define AV_ICD_SHARED_LOCK_HOLD_HPP

namespace av {
class SharedThreadLock;
}

namespace av::icd {

class SharedLockHold {
public:
    explicit SharedLockHold(SharedThreadLock &lock);
    ~SharedLockHold();
    SharedLockHold(const SharedLockHold &) = delete;
    SharedLockHold &operator=(const SharedLockHold &) = delete;

private:
    SharedThreadLock &lock_;
};

}

#endif
