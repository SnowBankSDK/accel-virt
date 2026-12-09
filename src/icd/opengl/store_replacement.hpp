#ifndef AV_GLICD_STORE_REPLACEMENT_HPP
#define AV_GLICD_STORE_REPLACEMENT_HPP

#include <stdint.h>

namespace av {
class ClientTransport;
}

namespace av::glicd {

class BufferPieces;
class GlContextTable;
class GuestGlContext;

// One call that gives a buffer a new store, from the moment the ICD's own checks of it pass: what the ICD holds of the
// old store ends only once the GL takes the call, since a refused call has no effect (GL 4.6 2.3.1).
class StoreReplacement {
public:
    StoreReplacement(GlContextTable &contexts, GuestGlContext &context, uint32_t buffer, intptr_t size, bool with_data);
    StoreReplacement(const StoreReplacement &) = delete;
    StoreReplacement &operator=(const StoreReplacement &) = delete;

    bool cut(BufferPieces &pieces, const void *data);
    void keeps();
    void refills();
    void open();
    bool taken();
    void took();
    void keep_flags(uint32_t buffer, uint32_t flags);

private:
    bool accepted();

    GlContextTable  &contexts_;
    GuestGlContext  &context_;
    ClientTransport &wire_;
    uint32_t        buffer_;
    intptr_t        size_;
    bool            with_data_;
    bool            elsewhere_;
    bool            doubted_;
    bool            judged_;
    bool            refills_;
};

}

#endif
