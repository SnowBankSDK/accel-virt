#ifndef AV_SOFTWARE_GL_HPP
#define AV_SOFTWARE_GL_HPP

#include "executor/host_lifecycle_gate.hpp"
#include "executor/shim/gl_display.hpp"

#include <cstdint>

namespace av {

class SoftwareGl {
public:
    static constexpr std::uint32_t uuid_bytes = 16u;

    SoftwareGl();
    SoftwareGl(const SoftwareGl &) = delete;
    SoftwareGl &operator=(const SoftwareGl &) = delete;

    bool               usable() const;
    const GlDisplay   *display() const;
    const std::uint8_t *uuid() const;
    DriverUuids         own_driver() const;
    void                learn_dma_buf_driver(const DriverUuids &driver);

private:
    void probe();

    HostLifecycleGate gate_;
    GlDisplay    display_;
    std::uint8_t uuid_[uuid_bytes];
    std::uint8_t driver_[uuid_bytes];
    bool         usable_;
};

}

#endif
