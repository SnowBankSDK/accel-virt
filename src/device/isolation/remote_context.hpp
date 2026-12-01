#ifndef AV_REMOTE_CONTEXT_HPP
#define AV_REMOTE_CONTEXT_HPP

#include "core/support/status.hpp"
#include "device/context/context_binding.hpp"
#include "device/context/context_label.hpp"

#include <stdint.h>

namespace av {

class BlobTable;
class CapsetInfo;
class ContextSetup;
class FenceInterrupts;
class Host;
class RendererLink;

class RemoteContext {
public:
    RemoteContext(Host &host, BlobTable &blobs, FenceInterrupts &interrupts, uint32_t id, const char *name);
    ~RemoteContext();
    RemoteContext(const RemoteContext &) = delete;
    RemoteContext &operator=(const RemoteContext &) = delete;

    [[nodiscard]] Status bind(const ContextSetup &setup, const CapsetInfo &capset, RendererLink &link,
                              Status &outcome);
    void                 unbind();
    void                 lose();
    void                 retire(uint64_t sequence, uint64_t deadline);
    bool                 retiring() const;
    bool                 awaits(uint64_t sequence) const;
    void                 earlier(uint64_t &deadline) const;
    bool                 pins(uint32_t resource) const;

    uint32_t id() const;
    const char *label() const;
    bool     bound() const;
    bool     lost() const;
    SubApi   sub_api() const;
    uint32_t doorbell() const;

    bool invariants_hold() const;

private:
    [[nodiscard]] Status connect_doorbell(uint32_t index, int &descriptor);
    void                 disconnect_doorbell();

    Host            &host_;
    FenceInterrupts &interrupts_;
    ContextBinding   binding_;
    uint32_t         id_;
    ContextLabel     label_;
    void            *doorbell_event_;
    bool             lost_;
    bool             retiring_;
    uint64_t         sequence_;
    uint64_t         deadline_;

    friend struct RemoteContextProbe;
};

}

#endif
