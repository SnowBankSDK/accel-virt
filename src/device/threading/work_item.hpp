#ifndef AV_WORK_ITEM_HPP
#define AV_WORK_ITEM_HPP

#include "device/host/host.hpp"

namespace av {

class WorkItem {
public:
    WorkItem();
    WorkItem(HostRoutine work, HostRoutine completion, void *context);

    void run() const;
    bool completes() const;
    void complete() const;

private:
    HostRoutine work_;
    HostRoutine completion_;
    void       *context_;
};

}

#endif
