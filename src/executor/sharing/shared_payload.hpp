#ifndef AV_SHARED_PAYLOAD_HPP
#define AV_SHARED_PAYLOAD_HPP

#include "executor/owned_fd.hpp"
#include "executor/sharing/driver_uuids.hpp"

#include <stdint.h>

namespace av {

class SharedPayload {
public:
    SharedPayload();
    SharedPayload(const SharedPayload &) = delete;
    SharedPayload &operator=(const SharedPayload &) = delete;

    void     keep(uint32_t handle_kind, OwnedFd &descriptor, const DriverUuids &exporter);
    void     adopt(SharedPayload &from);
    void     drop();
    bool     held() const;
    uint32_t handle_kind() const;
    uint64_t extent() const;
    int      dma_buf() const;
    int      opaque_for(const DriverUuids &importer) const;

private:
    OwnedFd     descriptor_;
    DriverUuids exporter_;
    uint64_t    extent_;
    uint32_t    handle_kind_;
};

}

#endif
