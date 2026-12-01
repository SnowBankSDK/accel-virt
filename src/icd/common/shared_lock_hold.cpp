#include "icd/common/shared_lock_hold.hpp"

#include "core/platform/shared_thread_lock.hpp"
#include "core/trace/function_scope.hpp"

namespace av::icd {

SharedLockHold::SharedLockHold(SharedThreadLock &lock) : lock_(lock)
{
    AV_SCOPE("SharedLockHold::SharedLockHold");
    lock_.acquire_shared();
}

SharedLockHold::~SharedLockHold()
{
    AV_SCOPE("SharedLockHold::~SharedLockHold");
    lock_.release_shared();
}

}
