#ifndef AV_D3D12_LIST_TYPE_HPP
#define AV_D3D12_LIST_TYPE_HPP

#include <stdint.h>

namespace av {

class D3d12ListType {
public:
    enum class Work : uint8_t { transfer, compute, graphics, bundles };

    explicit D3d12ListType(uint32_t type);

    bool admits(Work work) const;

private:
    uint32_t type_;
};

}

#endif
