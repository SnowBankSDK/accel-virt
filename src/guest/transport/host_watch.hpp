#ifndef AV_HOST_WATCH_HPP
#define AV_HOST_WATCH_HPP

#include <stdint.h>

namespace av {

class TransportRing;

class HostWatch {
public:
    explicit HostWatch(const TransportRing &ring);
    HostWatch(const HostWatch &) = delete;
    HostWatch &operator=(const HostWatch &) = delete;

    void     read_page(const uint8_t *page);
    bool     reads_page() const;
    uint64_t completed() const;
    bool     faulted() const;
    uint32_t fault_code() const;
    uint64_t head() const;
    uint64_t progress() const;
    uint64_t beat() const;

private:
    bool     faulted_by_host() const;
    uint64_t word(uint32_t offset) const;

    const TransportRing &ring_;
    const uint8_t       *page_;
};

}

#endif
