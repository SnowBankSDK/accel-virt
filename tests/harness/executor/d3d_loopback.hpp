#ifndef AV_D3D_LOOPBACK_HPP
#define AV_D3D_LOOPBACK_HPP

#include "proto/client/client_blob_arena.hpp"
#include "harness/transport/roomed_transport.hpp"
#include "proto/resources/host_memory_request.hpp"
#include "proto/submission/blob_role.hpp"
#include "proto/wire/wire_arena.hpp"

#include <cstddef>
#include <cstdint>

namespace av {

class D3dBackend;
class HostMemorySource;
class ImportedBlob;
class ImportTable;
class SourceMemory;

class D3dLoopback final : public RoomedTransport {
public:
    static constexpr std::size_t   command_bytes = 1u << 20u;
    static constexpr std::size_t   reply_bytes = 64u * 1024u;
    static constexpr std::size_t   arena_bytes = 4u << 20u;
    static constexpr std::uint32_t max_memories = 64u;
    static constexpr std::uint32_t domain = 1u;

    D3dLoopback(D3dBackend &backend, ImportTable &imports, HostMemorySource *source = nullptr,
                std::size_t region_bytes = 0u, std::size_t lent_bytes = 0u);
    ~D3dLoopback();
    D3dLoopback(const D3dLoopback &) = delete;
    D3dLoopback &operator=(const D3dLoopback &) = delete;

    std::uint8_t *guest(std::size_t offset) const;
    std::uint64_t open_memory(HostMemoryRequest request, std::uint64_t bytes);
    std::uint8_t *memory(std::uint64_t handle, std::uint64_t offset = 0u) const;
    const SourceMemory *source_memory(std::uint64_t handle) const;
    void          close_memory(std::uint64_t handle);
    std::uint8_t *take_placed_heap(std::uint64_t heap, std::uint64_t bytes);

    WireWriter       request_writer() override;
    TransportResult  send_async(uint32_t command_id, WireWriter &writer) override;
    TransportResult  send_sync(uint32_t command_id, WireWriter &writer, WireReader &reply) override;
    void             end_call() override;
    WireArena       &decode_arena() override;
    ClientBlobArena &blobs() override;

    uint32_t refused() const;
    // Every batch from here on is one a guest kernel packet waits for.
    void     await_batches();
    void     open_batch();
    void     close_batch();

private:
    bool run(uint32_t command_id, WireWriter &writer, bool awaited, std::size_t &answered);
    struct Held {
        ImportedBlob *blob = nullptr;
        std::uint64_t handle = 0u;
    };

    bool open(HostMemoryRequest request, std::uint64_t bytes, Held &held, const BlobRole &role = BlobRole());
    void close(Held &held);

    D3dBackend       &backend_;
    ImportTable      &imports_;
    HostMemorySource *source_;
    uint8_t          *command_;
    uint8_t          *reply_;
    uint8_t          *arena_block_;
    WireArena         arena_;
    WireArena         decode_arena_;
    ClientBlobArena   blobs_;
    uint32_t          refused_;
    bool              batch_open_;
    bool              awaited_ = false;
    uint64_t          answers_;
    std::uint64_t     next_key_;
    Held              region_;
    Held              memories_[max_memories];
    struct Mapped {
        void         *address = nullptr;
        std::uint64_t bytes = 0u;
    };
    Mapped            mapped_[max_memories];
};

}

#endif
