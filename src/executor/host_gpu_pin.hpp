#ifndef AV_HOST_GPU_PIN_HPP
#define AV_HOST_GPU_PIN_HPP

#include "proto/context/device_uuid.hpp"

#include <stdint.h>

namespace av {

class HostGpuPin {
public:
    explicit HostGpuPin(const char *text);

    bool admits(const uint8_t *uuid) const;

private:
    DeviceUuid uuid_;
    bool       pinned_;
    bool       named_;
};

}

#endif
