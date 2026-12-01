#ifndef AV_SHARED_COMMANDS_HPP
#define AV_SHARED_COMMANDS_HPP

#include "core/support/status.hpp"
#include "device/control/status_answers.hpp"

#include <stdint.h>

namespace av {

class ContextPlane;
class ControlRequest;
class ExportService;
class HeldRequests;
class Host;
class ServiceThread;
class SharedRelease;
template <typename T>
class ErrandPool;

class SharedCommands {
public:
    SharedCommands(Host &host, ContextPlane &contexts, ExportService &exports, const uint8_t *gpu_uuid,
                   ServiceThread &service, ErrandPool<SharedRelease> &releases, HeldRequests &held);
    SharedCommands(const SharedCommands &) = delete;
    SharedCommands &operator=(const SharedCommands &) = delete;

    bool answer(ControlRequest &request, uint32_t type);

private:
    Host          &host_;
    ContextPlane  &contexts_;
    ExportService &exports_;
    const uint8_t *gpu_uuid_;
    ServiceThread &service_;
    ErrandPool<SharedRelease> &releases_;
    HeldRequests  &held_;
    StatusAnswers  release_answers_;
};

}

#endif
