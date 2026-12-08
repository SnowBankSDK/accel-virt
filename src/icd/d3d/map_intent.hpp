#ifndef AV_D3D_MAP_INTENT_HPP
#define AV_D3D_MAP_INTENT_HPP

#include <stdint.h>

namespace av::d3d {

class MapIntent {
public:
    static constexpr uint32_t copy_no_overwrite = 0x1u;
    static constexpr uint32_t copy_discard = 0x2u;

    explicit MapIntent(uint32_t ddi_type);

    [[nodiscard]] bool     reads_back() const;
    [[nodiscard]] bool     writes() const;
    [[nodiscard]] bool     discards() const;
    [[nodiscard]] uint32_t copy_flags() const;

private:
    uint32_t type_;
};

}

#endif
