#ifndef AV_ICD_DEVICE_COMMAND_GATE_HPP
#define AV_ICD_DEVICE_COMMAND_GATE_HPP

#include <stdint.h>

namespace av::icd {

// The extensions a device was created with, and so which of its extension commands vkGetDeviceProcAddr answers.
class DeviceCommandGate {
public:
    DeviceCommandGate();

    void               enable(const char *const *names, uint32_t count);
    [[nodiscard]] bool admits(const char *name) const;

    bool invariants_hold() const;

private:
    bool     enabled(const char *extension) const;
    uint32_t command_id(const char *name) const;

    uint64_t host_;
    uint32_t guest_;
};

}

#endif
