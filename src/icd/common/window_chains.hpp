#ifndef AV_ICD_WINDOW_CHAINS_HPP
#define AV_ICD_WINDOW_CHAINS_HPP

#include <stdint.h>

namespace av::icd {
enum class SlotLayout : uint32_t {
    rgba_bottom_up,
    rgba_top_down,
    bgra_top_down,
};

// How a slot's memory is laid out: as rows any API of the host reads, or as the host's Direct3D lays it out for the
// GPU's other APIs, which is the only layout some GLs take a texture to draw into in.
enum class SlotStorage : uint32_t {
    rows,
    host_layout,
};

class WindowChains {
public:
    static constexpr uint32_t max_slots = 3u;

    WindowChains(const WindowChains &) = delete;
    WindowChains &operator=(const WindowChains &) = delete;

    virtual bool open(void *window, uint64_t luid, uint32_t width, uint32_t height, SlotLayout layout,
                      SlotStorage storage, uint32_t slots, uint64_t *ids, uint64_t *bytes) = 0;
    virtual bool present(void *window, uint32_t slot) = 0;
    virtual bool settled(void *window, uint32_t slot) = 0;
    virtual void close(void *window) = 0;

protected:
    WindowChains() = default;
    ~WindowChains() = default;
};

}

#endif
