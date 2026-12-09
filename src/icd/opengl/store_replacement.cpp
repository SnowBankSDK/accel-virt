#include "icd/opengl/store_replacement.hpp"

#include "core/trace/function_scope.hpp"
#include "icd/opengl/buffer_pieces.hpp"
#include "icd/opengl/gl_context_table.hpp"
#include "icd/opengl/guest_gl_context.hpp"
#include "icd/opengl/mapped_buffers.hpp"
#include "proto/generated/glmem/glmem_dispatch_client.h"

namespace av::glicd {

// The transport is taken while the context is made: a call lost on the way leaves the context without a wire, and the
// verdict sent through the same transport then goes unanswered.
StoreReplacement::StoreReplacement(GlContextTable &contexts, GuestGlContext &context, uint32_t buffer, intptr_t size,
                                   bool with_data)
    : contexts_(contexts), context_(context), wire_(*context.wire()), buffer_(buffer), size_(size), with_data_(with_data),
      elsewhere_(contexts.held_elsewhere(context, buffer)), doubted_(false), judged_(false), refills_(false)
{
    AV_SCOPE("StoreReplacement::StoreReplacement");
}

// Data too large for one command follows the call in pieces, which a refused call must not write into the old store.
bool StoreReplacement::cut(BufferPieces &pieces, const void *data)
{
    AV_SCOPE("StoreReplacement::cut");
    const bool cut = pieces.cuts_write(size_, data);
    doubted_ = doubted_ || cut;
    return cut;
}

// The call leaves state here that only a taken call may and that is used at once: the pages a pin lends, given back
// when the GL refuses the store, so the host is asked.
void StoreReplacement::keeps()
{
    AV_SCOPE("StoreReplacement::keeps");
    doubted_ = true;
}

// glBufferData: the storage it leaves is mutable whether the GL takes the call or not (GL 4.6 6.2), so what the ICD
// knows of the storage outlives it, here and in the share group.
void StoreReplacement::refills()
{
    AV_SCOPE("StoreReplacement::refills");
    refills_ = true;
}

// Before the call is sent. The host is asked only when a refusal it alone can see (a name that is no buffer, immutable
// storage, unknown flag bits, no memory) would leave state here wrong.
void StoreReplacement::open()
{
    AV_SCOPE("StoreReplacement::open");
    judged_ = doubted_ || elsewhere_ || context_.mappings().holds(buffer_);
    if (judged_) static_cast<void>(glmemproto::av_glmem_MarkGlErrors(wire_));
}

bool StoreReplacement::taken()
{
    AV_SCOPE("StoreReplacement::taken");
    if (judged_ && !accepted()) return false;
    took();
    return true;
}

// The flags of the storage the call made, judged now when the host was asked, or when they are first read otherwise.
void StoreReplacement::keep_flags(uint32_t buffer, uint32_t flags)
{
    AV_SCOPE("StoreReplacement::keep_flags");
    if (judged_)
        context_.mappings().keep_flags(buffer, flags);
    else
        context_.mappings().await_flags(buffer, flags);
}

// The host took the store: the mappings and storage flags of the old one end here and in every context of the share
// group that holds them (GL 4.6 6.2, 5.1.3). A store that makes immutable storage also ends what every context knows
// of the storage.
void StoreReplacement::took()
{
    AV_SCOPE("StoreReplacement::took");
    if (refills_)
        context_.mappings().refill(buffer_, size_, with_data_);
    else
        context_.mappings().replace(buffer_, size_, with_data_);
    if (elsewhere_ || !refills_) contexts_.end_elsewhere(context_, 1, &buffer_);
}

// An unanswered verdict leaves everything as it was: a call not known to be taken has changed nothing the ICD holds.
bool StoreReplacement::accepted()
{
    AV_SCOPE("StoreReplacement::accepted");
    uint32_t error = 0u;
    return glmemproto::av_glmem_ErrorsSinceMark(wire_, &error) && error == 0u;
}

}
