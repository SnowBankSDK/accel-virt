#ifndef AV_PAYLOAD_OF_HPP
#define AV_PAYLOAD_OF_HPP

#include "executor/owned_fd.hpp"
#include "executor/sharing/driver_uuids.hpp"
#include "executor/sharing/shared_payload.hpp"

#include <cstdint>

namespace av {

// A copy of a descriptor kept as a share keeps an export: the handle kind, and the driver and device it claims.
class PayloadOf {
public:
    PayloadOf(std::uint32_t handle_kind, int fd, const DriverUuids &exporter = DriverUuids())
    { OwnedFd copy;
      if (copy.hold_copy(fd)) payload_.keep(handle_kind, copy, exporter); }

    operator const SharedPayload &() const { return payload_; }

private:
    SharedPayload payload_;
};

}

#endif
