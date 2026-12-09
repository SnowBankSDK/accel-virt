#ifndef AV_DRIVER_UUIDS_HPP
#define AV_DRIVER_UUIDS_HPP

#include <stdint.h>

namespace av {

class DriverUuids {
public:
    static constexpr uint32_t bytes = 16u;

    DriverUuids();
    DriverUuids(const uint8_t *driver, const uint8_t *device);

    bool known() const;
    bool same(const DriverUuids &other) const;

private:
    uint8_t driver_[bytes];
    uint8_t device_[bytes];
    bool    known_;
};

}

#endif
