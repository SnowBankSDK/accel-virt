// THIS FILE IS GENERATED. DO NOT EDIT.
// Regenerate with: python -m av_codegen.d3d --xml tools/codegen/registry/glmem.toml --out ...

#pragma once

#include <stdint.h>

#include "proto/client/client_transport.hpp"
#include "proto/generated/glmem/glmem_wire_types.h"

namespace av::glmemproto {

// One wrapper per command: false when it could not be encoded or sent, or -
// for a command with a reply - when the answer did not decode.

// Whether an OpenGL buffer can be placed in a slice of a block of slice memory (PlaceBufferSlice): 1 when the
// host's context imports memory objects, places a buffer in one by name at an offset, and marks each of its batches
// with a fence the GPU signals, 0 when it cannot - the guest then keeps its copies of what it maps, as before
// (docs/mapped-buffers-plan.md).
[[nodiscard]] bool av_glmem_QueryBufferSlicesGL(::av::ClientTransport& t, uint32_t* supported);
// The buffer `buffer` of the context, which has no storage yet, from now on is `bytes` at `offset` of the memory object
// `memory` - a block of the context's slice memory, named by the handle IMPORT_BLOB answered (docs/host-memory.md) - which the
// guest writes and the host GPU reads or writes in place. `flags` are the storage flags the application gave its
// glBufferStorage, which the host records as the buffer's (BufferStorageState). Answers 1 when the host placed it, and 0 when
// it did not: a `memory` the context did not import, an `offset` and `bytes` that are not inside it, a buffer that already
// has immutable storage, or a host GL that refused the storage. A refusal records no GL error and counts nothing; the guest
// then specifies the buffer's storage the ordinary way. The host keeps an imported block until its GPU work has run and every
// buffer placed in it was forgotten or deleted.
[[nodiscard]] bool av_glmem_PlaceBufferSlice(::av::ClientTransport& t, uint32_t buffer, uint64_t memory, uint64_t offset, uint64_t bytes, uint32_t flags, uint32_t* placed);
// The buffer was placed in a slice (PlaceBufferSlice) and is deleted by the commands before this one: the host stops
// counting it among the buffers that keep the block it was placed in.
[[nodiscard]] bool av_glmem_ForgetBufferSlice(::av::ClientTransport& t, uint32_t buffer);
// `data` into the buffer `buffer` at `offset`: bytes the ICD writes of its own accord, never an application's
// glBufferSubData - the data of a store call it sends after the call, what the application wrote through a map, or a sub-data
// into a buffer it placed in a slice (PlaceBufferSlice) and judged itself - written by the host GPU after the commands before
// this one and before the commands after it, whatever storage flags the application gave the buffer and whatever pages hold
// its store (a memory object's take them by a copy). An `offset` and size the buffer does not hold record GL_INVALID_VALUE.
[[nodiscard]] bool av_glmem_WriteBuffer(::av::ClientTransport& t, uint32_t buffer, uint64_t offset, const void* data, uint64_t data_size);
// Marks the context's GL errors as they stand before the command after this one: the host first takes every error the
// GL holds into the counts it publishes (ErrorsSinceMark compares with them). Nothing the guest's glGetError reads changes.
[[nodiscard]] bool av_glmem_MarkGlErrors(::av::ClientTransport& t);
// A GL error the commands since MarkGlErrors raised, the lowest when they raised several, 0 when they raised none: the
// guest asks whether the host refused a call that ends state the guest holds (a buffer's mappings and storage flags when it
// is given a new store), since a refused call has no effect (GL 4.6 2.3.1). The errors stay in the counts the guest's
// glGetError reads; without a mark the counts since the context began are compared.
[[nodiscard]] bool av_glmem_ErrorsSinceMark(::av::ClientTransport& t, uint32_t* error);
// The store of the buffer `buffer` as the application made it, which the host records for the share group from each store
// call its GL took: `state` is 1 for glBufferData's store, 2 for glBufferStorage's (or a placed slice's), 3 for a memory
// object's (glBufferStorageMemEXT) and 4 for pinned pages (PinBuffer), with `flags` the storage flags the application gave
// (glBufferData's and a pin's are GL 4.6 Table 6.3's, MAP_READ_BIT | MAP_WRITE_BIT | DYNAMIC_STORAGE_BIT, a memory object's
// none) and `size` its size in bytes. A buffer no store call made storage for is answered as its GL holds it: `state` 0 when
// the name is no buffer object, else 1 or 2 with its BUFFER_STORAGE_FLAGS and BUFFER_SIZE. `refused` is 1 when the GL
// refused the last store call this context sent on the buffer, which then has no effect (GL 4.6 2.3.1). The guest asks when it
// first reads what it kept of a store call it did not wait on, or of a buffer whose store it did not see made (a map, a
// sub-data, a flags query): a load that makes many buffers then waits on the host for none of them. The host's own queries
// raise no error the guest's glGetError reads.
[[nodiscard]] bool av_glmem_BufferStorageState(::av::ClientTransport& t, uint32_t buffer, uint32_t* state, uint32_t* flags, uint64_t* size, uint32_t* refused);
// The buffer `buffer` of the context, a name glGenBuffers gave (the call makes it a buffer object, as binding it does), from
// now on is `bytes` at `offset` of the memory `memory`, the application's own pages the guest lent (IMPORT_BLOB): the
// glBufferData of GL_EXTERNAL_VIRTUAL_MEMORY_BUFFER_AMD with `usage` (AMD_pinned_memory). The host makes it with its own GL's
// AMD_pinned_memory over its mapping of those pages, so a later store call on the buffer re-specifies it as the extension
// says, and keeps that mapping until every context of the share group has finished the work it issued before the pin
// ended, whenever the guest gives the memory back. A pin the host cannot make, for any reason, records
// GL_INVALID_OPERATION and has no effect, as the extension requires; one it makes is recorded as pinned storage with the
// flags glBufferData gives (BufferStorageState).
[[nodiscard]] bool av_glmem_PinBuffer(::av::ClientTransport& t, uint32_t buffer, uint64_t memory, uint64_t offset, uint64_t bytes, uint32_t usage);
// `data` at `offset` of the store the last store call before this one made (glBufferData, glBufferStorage or a named
// form, sent without the data the guest cuts into these pieces): the host writes it into that call's buffer, whatever storage
// flags the application gave and whatever pages hold the store, when its GL took the call, and drops it when the host or its
// GL refused the call, which then has no effect (GL 4.6 2.3.1), so the guest sends the pieces without waiting for the
// verdict. Pieces no store call precedes, or that an allocating command came between, are dropped. An `offset` and size the
// store does not hold record GL_INVALID_VALUE.
[[nodiscard]] bool av_glmem_StoreData(::av::ClientTransport& t, uint64_t offset, const void* data, uint64_t data_size);

}  // namespace av::glmemproto
