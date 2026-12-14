#ifndef AV_HOST_RAM_POLICY_HPP
#define AV_HOST_RAM_POLICY_HPP

#include <stdint.h>

namespace av {

class HostRamPolicy {
public:
    static constexpr uint64_t mebibyte = 1ull << 20;
    static constexpr uint64_t auto_floor = 4ull << 30;
    static constexpr uint64_t auto_divisor = 4u;
    static constexpr uint64_t least_reserve = 512ull << 20;
    // A host taken down to 1 GiB available had no free block of 8 kB left and its kernel killed QEMU for a 32 kB
    // allocation; taken down to 2.3 GiB by the same guest allocation it lost its large blocks for a second and went on.
    static constexpr uint64_t least_floor = 2ull << 30;
    static constexpr uint64_t floor_divisor = 16u;
    static constexpr uint64_t least_budget = 1ull << 30;
    // QEMU and the executor with the Direct3D runtimes took 1.05 GiB of their own beside the guest's RAM, and the
    // guest's desktop 0.4 GiB of video memory, on a host whose guest did nothing else; and three minutes after the
    // guest started that host had up to 0.5 GiB less available than its count at the start less these predicted.
    static constexpr uint64_t stack_share = 2ull << 30;
    // Where video memory is the host's RAM, an application that fills the video memory still makes the staging and
    // readback buffers it reads that memory through: they are system memory to it, and never refused for video
    // memory being full. This much of the host's RAM video memory leaves them.
    static constexpr uint64_t staging_share = 512ull << 20;
    // The prediction of what a host can give was up to 1 GiB short of what it then gave. Told less than this, a guest
    // on a busy host had an adapter of 0.5 GiB that no application could use, while the host had 1.3 GiB to give; told
    // more than the host has, it is refused at the top by what the host has available at each request.
    static constexpr uint64_t least_video = 2ull << 30;

    HostRamPolicy();
    explicit HostRamPolicy(uint32_t reserve_mib);

    uint32_t reserve_mib() const;
    uint64_t reserve_for(uint64_t host_total) const;
    uint64_t floor_for(uint64_t host_total) const;
    uint64_t budget_for(uint64_t host_total, uint64_t guest_ram) const;
    uint64_t budget_within(uint64_t budget, uint64_t host_total, uint64_t available, uint64_t owed) const;
    uint64_t video_share_of(uint64_t budget) const;
    uint64_t video_told(uint64_t budget, uint64_t within) const;
    uint64_t owed_to(uint64_t guest_ram, uint64_t own_resident, uint64_t shared_resident) const;

private:
    uint32_t reserve_mib_;
};

}

#endif
