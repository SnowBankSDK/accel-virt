#ifndef AV_D3D_SHARED_LAYOUT_REQUEST_HPP
#define AV_D3D_SHARED_LAYOUT_REQUEST_HPP

#include <stdint.h>

namespace av::d3d {

class SharedLayoutRequest {
public:
    enum class Layout : uint32_t { rows, host };

    static constexpr uint32_t most_threads = 8u;

    SharedLayoutRequest();
    SharedLayoutRequest(const SharedLayoutRequest &) = delete;
    SharedLayoutRequest &operator=(const SharedLayoutRequest &) = delete;

    bool ask(uint32_t thread, Layout layout);
    void withdraw(uint32_t thread);
    bool asked_by(uint32_t thread) const;
    bool rows_asked_by(uint32_t thread) const;

private:
    uint32_t slot_of(uint32_t thread) const;

    uint32_t threads_[most_threads];
    uint32_t layouts_[most_threads];
};

}

#endif
