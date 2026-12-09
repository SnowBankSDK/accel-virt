#ifndef AV_GL_PENDING_CHARGES_HPP
#define AV_GL_PENDING_CHARGES_HPP

#include "executor/opengl/gl_texture_shape.hpp"
#include "executor/opengl/gl_vram_books.hpp"

#include <stdint.h>

namespace av {

class GlGroupBooks;

// The charges of one command the driver has not judged yet. GL leaves an object as it was when it refuses a
// command, so each row is held at the larger of its old and new size until the verdict, and takes its new size
// only if the driver kept the command; whether a texture is sparse, read as its storage is asked for, is recorded
// only then too. A kept row is the charging books' from then on, and the share group's other books give theirs back.
class GlPendingCharges {
public:
    // The most rows one command charges: a mipmap generation remakes every level of all six faces of a cube map.
    static constexpr uint32_t most_rows = GlTextureShape::most_levels * 6u;

    GlPendingCharges();
    GlPendingCharges(const GlPendingCharges &) = delete;
    GlPendingCharges &operator=(const GlPendingCharges &) = delete;

    void               begin(GlGroupBooks &group, GlVramBooks &books);
    [[nodiscard]] bool raise(GlVramBooks::Kind kind, uint32_t name, uint32_t slot, uint64_t bytes);
    void               mark(uint32_t name, bool sparse, uint64_t texel_bytes);
    void               keep();
    void               undo();

    bool pending() const;

    bool invariants_hold() const;

private:
    struct Row {
        GlVramBooks::Kind kind_;
        uint32_t          name_;
        uint32_t          slot_;
        uint64_t          before_;
        uint64_t          after_;
    };

    void clear();

    GlGroupBooks *group_;
    GlVramBooks  *books_;
    Row           rows_[most_rows];
    uint32_t      count_;
    uint32_t      marked_name_;
    uint64_t      marked_texel_;
    bool          marked_;
    bool          marked_sparse_;
};

}

#endif
