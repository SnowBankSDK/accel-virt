#ifndef AV_EARLY_RELEASES_HPP
#define AV_EARLY_RELEASES_HPP

#include <stdint.h>

namespace av {

// The ids the guest's kernel let go of before any session had published them. The kernel sends a release on its
// own queue the moment it destroys an allocation; the session's command that publishes the same id waits in that
// session's ring and can be run after it.
class EarlyReleases {
public:
    static constexpr uint32_t capacity = 1024u;

    EarlyReleases();
    EarlyReleases(const EarlyReleases &) = delete;
    EarlyReleases &operator=(const EarlyReleases &) = delete;

    void     note(uint32_t domain, uint64_t id);
    bool     take(uint32_t domain, uint64_t id);
    void     forget_domain(uint32_t domain);
    uint32_t waiting() const;
    uint64_t noted() const;
    uint64_t taken() const;
    uint64_t displaced() const;

    bool invariants_hold() const;

private:
    uint32_t domains_[capacity];
    uint64_t ids_[capacity];
    uint32_t next_;
    uint32_t waiting_;
    uint64_t noted_;
    uint64_t taken_;
    uint64_t displaced_;
};

}

#endif
