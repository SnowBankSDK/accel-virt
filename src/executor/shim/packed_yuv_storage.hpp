#ifndef AV_PACKED_YUV_STORAGE_HPP
#define AV_PACKED_YUV_STORAGE_HPP

#include <stdint.h>

struct ID3D11Device;
struct D3D11_TEXTURE2D_DESC;

namespace av {

// Windows expects every Direct3D 11 adapter to hold YUY2 textures, and a host whose Vulkan driver has no packed
// 4:2:2 format (NVIDIA's) refuses them. Such a host stores one as R8G8B8A8 at half its width: the bytes are the
// same, and R8G8B8A8 is the view Direct3D gives of a YUY2 texture's bytes.
class PackedYuvStorage {
public:
    explicit PackedYuvStorage(ID3D11Device &device);

    uint32_t support() const;
    bool     store(D3D11_TEXTURE2D_DESC &texture) const;

private:
    uint32_t host_support_;
    uint32_t stored_support_;
};

}

#endif
