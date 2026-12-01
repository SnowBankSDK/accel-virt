#ifndef AV_D3D12_INDIRECT_STRIDE_HPP
#define AV_D3D12_INDIRECT_STRIDE_HPP

#include <stdint.h>

struct ID3D12CommandSignature;

namespace av {

class D3d12RootLayout;

class D3d12IndirectStride {
public:
    D3d12IndirectStride();
    D3d12IndirectStride(uint32_t stride, bool addressed);
    D3d12IndirectStride(uint32_t stride, bool addressed, uint32_t pipeline, uint64_t root);
    explicit D3d12IndirectStride(uint32_t stride);

    [[nodiscard]] bool stamp(ID3D12CommandSignature *signature) const;
    [[nodiscard]] bool read(ID3D12CommandSignature *signature);
    bool addressed() const;
    bool reaches(uint64_t offset, uint32_t count, uint64_t width) const;
    uint32_t pipeline() const;
    bool     runs_under(const D3d12RootLayout *bound) const;

private:
    static constexpr uint64_t word_bytes = 4u;

    struct Stamp {
        uint64_t root_;
        uint32_t stride_;
        uint32_t addressed_;
        uint32_t pipeline_;
        uint32_t reserved_;
    };

    uint64_t root_;
    uint32_t stride_;
    uint32_t pipeline_;
    bool     addressed_;
};

}

#endif
