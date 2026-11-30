#ifndef AV_I915_SNOOP_HPP
#define AV_I915_SNOOP_HPP

#include "core/support/status.hpp"

#include <stdint.h>

namespace av {

class I915Snoop {
public:
    I915Snoop();
    ~I915Snoop();
    I915Snoop(const I915Snoop &) = delete;
    I915Snoop &operator=(const I915Snoop &) = delete;

    [[nodiscard]] Status snoop(int64_t render_minor, int fd);

private:
    static constexpr uint32_t driver_name_bytes = 8u;

    [[nodiscard]] bool opened(int64_t render_minor);
    [[nodiscard]] bool control(unsigned long request, void *argument) const;
    void               close_node();

    int     node_;
    int64_t minor_;
};

}

#endif
