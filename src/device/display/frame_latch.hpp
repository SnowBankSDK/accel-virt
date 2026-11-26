#ifndef AV_FRAME_LATCH_HPP
#define AV_FRAME_LATCH_HPP

#include <stdint.h>

namespace av {

class FrameLatch {
public:
    FrameLatch();

    void     post(uint32_t frame, uint64_t key);
    bool     latch(uint64_t blanks);
    void     hold(bool held);
    uint32_t latched() const;
    bool     awaits(uint64_t key) const;
    bool     shows(uint64_t key) const;
    bool     take_unshown(uint64_t &key);
    void     clear();
    uint64_t posts() const;
    uint64_t posts_dropped() const;
    uint64_t blanks_held() const;

    bool invariants_hold() const;

private:
    uint32_t pending_frame_;
    uint64_t pending_key_;
    uint32_t latched_frame_;
    uint64_t latched_key_;
    bool     unshown_;
    bool     held_;
    bool     pending_held_;
    uint64_t posts_;
    uint64_t posts_dropped_;
    uint64_t blanks_held_;

    friend struct FrameLatchProbe;
};

}

#endif
