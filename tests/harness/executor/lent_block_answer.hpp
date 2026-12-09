#ifndef AV_LENT_BLOCK_ANSWER_HPP
#define AV_LENT_BLOCK_ANSWER_HPP

#include <cstdint>

namespace av {

class GlDisplay;
class HostMemorySource;

// Whether the GL of the GPU with this UUID takes a block of that GPU's memory source as a memory object, asked of the
// driver on a context of its own: a full-stack test judges the executor's offer of buffer slices by the driver's
// answer, never by which vendor made the driver.
class LentBlockAnswer {
public:
    explicit LentBlockAnswer(const std::uint8_t *uuid);
    LentBlockAnswer(const LentBlockAnswer &) = delete;
    LentBlockAnswer &operator=(const LentBlockAnswer &) = delete;

    bool asked() const;
    bool taken() const;

private:
    void ask(const GlDisplay *display, HostMemorySource *source);

    bool asked_;
    bool taken_;
};

}

#endif
