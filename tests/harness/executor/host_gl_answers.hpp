#ifndef AV_HOST_GL_ANSWERS_HPP
#define AV_HOST_GL_ANSWERS_HPP

#include <cstdint>

namespace av {

// What the GL current on the calling thread, and its EGL display, take from a dma-buf, asked of the driver itself: a
// device test expects the executor's path from the driver's answer, never from which vendor made the driver.
class HostGlAnswers {
public:
    HostGlAnswers();

    bool takes_memory_object(int fd, std::uint64_t bytes) const;
    bool takes_rows(std::uint32_t fourcc) const;
    bool takes(std::uint32_t fourcc, std::uint64_t modifier) const;
    bool external_only(std::uint32_t fourcc, std::uint64_t modifier) const;

private:
    bool listed(std::uint32_t fourcc, std::uint64_t modifier, bool &external) const;

    void (*create_)(int, unsigned *);
    void (*parameter_)(unsigned, unsigned, const int *);
    void (*import_)(unsigned, std::uint64_t, unsigned, int);
    void (*delete_)(int, const unsigned *);
    unsigned (*error_)();
    unsigned (*query_)(void *, int, int, std::uint64_t *, unsigned *, int *);
};

}

#endif
