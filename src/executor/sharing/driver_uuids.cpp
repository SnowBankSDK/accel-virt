#include "executor/sharing/driver_uuids.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

DriverUuids::DriverUuids() : driver_{}, device_{}, known_(false)
{
    AV_SCOPE("DriverUuids::DriverUuids");
}

// A driver that does not fill the ID properties leaves zeros, and two such drivers must not pass for one.
DriverUuids::DriverUuids(const uint8_t *driver, const uint8_t *device) : driver_{}, device_{}, known_(false)
{
    AV_SCOPE("DriverUuids::DriverUuids");
    if (driver == nullptr || device == nullptr) return;
    uint8_t driver_bits = 0u;
    uint8_t device_bits = 0u;
    for (uint32_t index = 0u; index < bytes; index++) {
        driver_bits |= driver[index];
        device_bits |= device[index];
    }
    if (driver_bits == 0u || device_bits == 0u) return;
    __builtin_memcpy(driver_, driver, bytes);
    __builtin_memcpy(device_, device, bytes);
    known_ = true;
}

bool DriverUuids::known() const
{
    AV_SCOPE("DriverUuids::known");
    return known_;
}

bool DriverUuids::same(const DriverUuids &other) const
{
    AV_SCOPE("DriverUuids::same");
    if (!known_ || !other.known_) return false;
    uint8_t difference = 0u;
    for (uint32_t index = 0u; index < bytes; index++)
        difference |= static_cast<uint8_t>((driver_[index] ^ other.driver_[index]) | (device_[index] ^ other.device_[index]));
    return difference == 0u;
}

}
