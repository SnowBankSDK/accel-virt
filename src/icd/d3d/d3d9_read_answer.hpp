#ifndef AV_D3D_D3D9_READ_ANSWER_HPP
#define AV_D3D_D3D9_READ_ANSWER_HPP

#include "icd/d3d/hresult.hpp"

#include <stdint.h>

namespace av::d3d {

// What the host's answer to a Direct3D 9 surface read means for the call that asked for it. Every answer has a meaning:
// none leaves the caller with contents the host did not read.
class D3d9ReadAnswer {
public:
    enum class Meaning : uint8_t { read, out_of_memory, device_lost, disagreement };

    explicit D3d9ReadAnswer(Hresult host);

    [[nodiscard]] Meaning meaning() const;

private:
    Hresult host_;
};

}

#endif
