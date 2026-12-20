#include "core/trace/state_writer.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/glmem/glmem_protocol_ids.h"
#include "harness/icd/gl_context_rig.hpp"
#include "icd/opengl/buffer_mapping.hpp"
#include "icd/opengl/buffer_shadows.hpp"
#include "icd/opengl/guest_gl_context.hpp"
#include "icd/opengl/mapped_buffers.hpp"

#include "gl_protocol_ids.h"

#include <cstdint>
#include <cstring>

using av::GlContextOptions;
using av::GlContextRig;
using av::Status;
using av::glicd::BufferMapping;
using av::glicd::BufferShadows;
using av::glicd::GuestGlContext;
using av::glicd::MappedBuffers;
namespace ids = av::glproto;

namespace av::glicd {

struct MappedBuffersProbe {
    static void miscount(MappedBuffers &mappings) { mappings.persistent_writers_++; }
    static BufferMapping &mapping(MappedBuffers &mappings, std::uint32_t buffer)
    {
        return *mappings.mappings_.find(buffer, 0u);
    }
    static bool maps(const MappedBuffers &mappings, std::uint32_t buffer)
    {
        return mappings.mappings_.find(buffer, 0u) != nullptr;
    }
    static bool knows(const MappedBuffers &mappings, std::uint32_t buffer)
    {
        return mappings.kept_flags_.find(buffer) != nullptr || mappings.known_.find(buffer) != nullptr;
    }
};

}

namespace {

constexpr std::uint32_t no_error = MappedBuffers::gl_no_error;
constexpr std::uint32_t invalid_value = MappedBuffers::gl_invalid_value;
constexpr std::uint32_t invalid_operation = MappedBuffers::gl_invalid_operation;
constexpr std::uint32_t out_of_memory = MappedBuffers::gl_out_of_memory;
constexpr std::uint32_t map_read = BufferMapping::map_read, map_write = BufferMapping::map_write;
constexpr std::uint32_t persistent = BufferMapping::map_persistent, explicit_flush = BufferMapping::map_flush_explicit;
constexpr std::uint32_t coherent = BufferMapping::map_coherent;

struct Rig {
    GlContextRig   context_rig;
    GuestGlContext context{context_rig.connection(), context_rig.platform(), context_rig.send_lock(),
                           context_rig.groups(), context_rig.lines(), context_rig.extensions(), context_rig.handles(), 1,
                           GlContextOptions()};
    BufferShadows  shadows{context_rig.platform()};
    MappedBuffers  mappings{context_rig.platform(), shadows, context.slices(), context_rig.groups().lock(),
                           context_rig.lines()};

    Rig()
    {
        context_rig.host().gl_made("renderer", "4.6");
        CHECK_STATUS(context.make(), Status::ok);
    }
    av::ScriptedHost    &host() { return context_rig.host(); }
    av::ClientTransport &wire() { return *context.wire(); }
    std::uint32_t        commands()
    {
        context.flush();
        return context_rig.kmt().commands();
    }
    std::uint32_t        id(std::uint32_t index) { return context_rig.kmt().command_id(index); }
    void                 storage(std::uint32_t access, std::int64_t bytes)
    {
        const std::uint64_t size = static_cast<std::uint64_t>(bytes);
        if ((access & (persistent | coherent)) != 0u)
            host().gl_storage_state(MappedBuffers::immutable_storage, map_read | map_write | persistent | coherent | 0x0100u,
                                    size);
        else
            host().gl_storage_state(MappedBuffers::mutable_storage, map_read | map_write | 0x0100u, size);
    }
    void                 size(std::int64_t bytes)
    {
        host().gl_bytes(reinterpret_cast<const std::uint8_t *>(&bytes), sizeof bytes);
    }
    void *map(std::uint32_t buffer, std::int64_t bytes, std::int64_t offset, std::int64_t length,
              std::uint32_t access, std::uint32_t expected)
    {
        std::uint64_t known = 0u;
        if (!av::glicd::MappedBuffersProbe::knows(mappings, buffer)) storage(access, bytes);
        else if (!shadows.size_of(buffer, known)) size(bytes);
        const std::uint64_t mapped = static_cast<std::uint64_t>(length == MappedBuffers::whole_buffer ? bytes - offset
                                                                                                        : length);
        const bool diffing_persistent = (access & (persistent | map_write)) == (persistent | map_write) &&
                                        ((access & explicit_flush) == 0u || (access & coherent) != 0u);
        const bool blank = !diffing_persistent &&
                           ((access & (explicit_flush | BufferMapping::map_invalidate_range |
                                       BufferMapping::map_invalidate_buffer)) != 0u ||
                            shadows.fresh(buffer));
        const bool keeps = !blank && shadows.covering(buffer, static_cast<std::uint64_t>(offset), mapped) == nullptr;
        if (expected == no_error && ((access & map_read) != 0u || keeps)) host().gl_bytes(nullptr, 0u);
        void *pointer = reinterpret_cast<void *>(0x1u);
        CHECK_EQ(mappings.map(wire(), buffer, offset, length, access, pointer), expected);
        CHECK(mappings.invariants_hold());
        return pointer;
    }
};

}

TEST(mapped_buffers, access_bits_and_arguments_are_judged_first)
{ Rig rig;
  constexpr struct {
      std::uint32_t buffer;
      std::int64_t  offset;
      std::int64_t  length;
      std::uint32_t access;
      std::uint32_t error;
  } refusals[] = {
      {1u, 0, 4, 0x0100u | map_read, invalid_value},
      {1u, 0, 4, 0x0080u | map_read, invalid_operation},
      {1u, 0, 4, 0x8000'0000u | map_write, invalid_value},
      {1u, 0, 4, 0u, invalid_operation},
      {1u, 0, 4, persistent, invalid_operation},
      {1u, 0, 4, map_read | BufferMapping::map_invalidate_range, invalid_operation},
      {1u, 0, 4, map_read | map_write | BufferMapping::map_invalidate_buffer, invalid_operation},
      {1u, 0, 4, map_read | BufferMapping::map_unsynchronized, invalid_operation},
      {1u, 0, 4, map_read | explicit_flush, invalid_operation},
      {1u, -1, 4, map_read, invalid_value},
      {1u, 0, 0, map_read, invalid_operation},
      {1u, 0, -2, map_write, invalid_value},
      {0u, 0, 4, map_read, invalid_operation},
  };
  const std::uint32_t before = rig.commands();
  for (const auto &row : refusals) {
    void *pointer = reinterpret_cast<void *>(0x1u);
    CHECK_EQ(rig.mappings.map(rig.wire(), row.buffer, row.offset, row.length, row.access, pointer), row.error);
    CHECK(pointer == nullptr);
  }
  CHECK_EQ(rig.commands(), before);
  CHECK_EQ(rig.mappings.held(), 0u);
  CHECK_EQ(rig.context_rig.log().lines(), 0u); }

TEST(mapped_buffers, a_range_past_the_buffer_or_a_buffer_the_host_does_not_size_is_refused)
{ Rig rig;
  std::uint32_t before = rig.commands();
  rig.host().gl_storage_state(MappedBuffers::mutable_storage, map_read | map_write | 0x0100u, ~0ull);
  rig.host().gl_bytes(nullptr, 0u);
  void *pointer = nullptr;
  CHECK_EQ(rig.mappings.map(rig.wire(), 3u, 0, 4, map_read, pointer), invalid_operation);
  CHECK_EQ(rig.commands() - before, 2u);
  CHECK_EQ(rig.id(before), av::glmemproto::kCmd_BufferStorageState);
  CHECK_EQ(rig.id(before + 1u), ids::kCmd_glGetNamedBufferParameteri64v);
  CHECK(rig.map(3u, -5, 0, 1, map_write, invalid_operation) == nullptr);
  CHECK(rig.map(10u, 16, 8, 9, map_write, invalid_value) == nullptr);
  CHECK(rig.map(11u, 16, 17, MappedBuffers::whole_buffer, map_write, invalid_value) == nullptr);
  CHECK(rig.map(12u, 16, 16, 1, map_write, invalid_value) == nullptr);
  CHECK(rig.map(13u, 0, 0, MappedBuffers::whole_buffer, map_write, invalid_value) == nullptr);
  const std::int64_t huge = static_cast<std::int64_t>(BufferMapping::max_length) + 1;
  CHECK(rig.map(14u, huge, 0, huge, map_write, out_of_memory) == nullptr);
  CHECK(rig.map(15u, INT64_MAX, 1, INT64_MAX, map_write, invalid_value) == nullptr);
  rig.context_rig.platform().fail_allocation_at(1u);
  CHECK(rig.map(16u, 16, 0, 4, map_write, out_of_memory) == nullptr);
  CHECK_EQ(rig.mappings.held(), 0u);
  before = rig.commands();
  CHECK(rig.map(3u, 16, 0, MappedBuffers::whole_buffer, map_write, no_error) != nullptr);
  CHECK_EQ(av::glicd::MappedBuffersProbe::mapping(rig.mappings, 3u).bytes(), 16u);
  CHECK(rig.map(4u, 16, 12, 4, map_write, no_error) != nullptr);
  CHECK_EQ(rig.commands() - before, 4u);
  CHECK_EQ(rig.mappings.held(), 2u);
  CHECK_EQ(rig.mappings.unmap(rig.wire(), 4u), no_error);
  before = rig.commands();
  CHECK(rig.map(4u, 16, 0, 17, map_write, invalid_value) == nullptr);
  CHECK_EQ(rig.commands(), before);
  CHECK(rig.map(4u, 16, 0, 4, map_write, no_error) != nullptr);
  CHECK_EQ(rig.commands() - before, 1u);
  CHECK_EQ(rig.id(before), ids::kCmd_glGetNamedBufferSubData); }

TEST(mapped_buffers, a_buffer_is_mapped_once_and_maps_go_past_the_old_bound)
{ Rig rig;
  constexpr std::uint32_t many = 128u;
  for (std::uint32_t buffer = 1u; buffer <= many; buffer++) {
    rig.mappings.keep_mutable(buffer);
    CHECK(rig.map(buffer, 4, 0, 4, map_write, no_error) != nullptr);
  }
  CHECK_EQ(rig.mappings.held(), many);
  for (std::uint32_t buffer = 1u; buffer <= many; buffer++) CHECK(rig.mappings.pointer_of(buffer) != nullptr);
  CHECK(rig.mappings.pointer_of(1u) != rig.mappings.pointer_of(2u));
  void *pointer = reinterpret_cast<void *>(0x1u);
  const std::uint32_t before = rig.commands();
  CHECK_EQ(rig.mappings.map(rig.wire(), 5u, 0, 4, map_write, pointer), invalid_operation);
  CHECK(pointer == nullptr);
  CHECK_EQ(rig.commands(), before);
  CHECK_EQ(rig.context_rig.log().holding("buffer maps are guest copies"), 1u);
  CHECK_EQ(rig.context_rig.log().lines(), 1u);
  CHECK(rig.mappings.invariants_hold());
  CHECK_EQ(rig.mappings.unmap(rig.wire(), 9u), no_error);
  CHECK_EQ(rig.mappings.held(), many - 1u); }

TEST(mapped_buffers, a_map_with_no_memory_to_hold_it_is_out_of_memory)
{ Rig rig;
  rig.mappings.keep_mutable(1u);
  rig.context_rig.platform().fail_allocation_at(1u);
  CHECK(rig.map(1u, 4, 0, 4, map_write, out_of_memory) == nullptr);
  CHECK_EQ(rig.mappings.held(), 0u);
  CHECK(rig.mappings.invariants_hold());
  CHECK(rig.map(1u, 4, 0, 4, map_write, no_error) != nullptr);
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, an_unmap_writes_back_what_was_mapped_and_gives_it_up)
{ Rig rig;
  auto *const bytes = static_cast<std::uint8_t *>(rig.map(6u, 8, 2, 4, map_write, no_error));
  CHECK(rig.mappings.pointer_of(6u) == bytes);
  CHECK(rig.mappings.pointer_of(0u) == nullptr);
  CHECK(rig.mappings.pointer_of(5u) == nullptr);
  bytes[3] = 0x44u;
  std::uint32_t before = rig.commands();
  CHECK_EQ(rig.mappings.unmap(rig.wire(), 5u), invalid_operation);
  CHECK_EQ(rig.mappings.unmap(rig.wire(), 0u), invalid_operation);
  CHECK_EQ(rig.commands(), before);
  CHECK_EQ(rig.mappings.unmap(rig.wire(), 6u), no_error);
  CHECK_EQ(rig.commands() - before, 1u);
  CHECK_EQ(rig.id(before), av::glmemproto::kCmd_WriteBuffer);
  CHECK(rig.mappings.pointer_of(6u) == nullptr);
  CHECK_EQ(rig.mappings.held(), 0u);
  CHECK_EQ(rig.mappings.unmap(rig.wire(), 6u), invalid_operation);
  CHECK(rig.map(6u, 8, 0, 8, map_read, no_error) != nullptr);
  before = rig.commands();
  CHECK_EQ(rig.mappings.unmap(rig.wire(), 6u), no_error);
  CHECK_EQ(rig.commands(), before);
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, an_explicit_flush_is_judged_and_sends_the_range_at_once)
{ Rig rig;
  CHECK(rig.map(2u, 16, 0, 16, map_write | explicit_flush, no_error) != nullptr);
  CHECK(rig.map(3u, 16, 0, 16, map_write, no_error) != nullptr);
  constexpr struct {
      std::uint32_t buffer;
      std::int64_t  offset;
      std::int64_t  length;
      std::uint32_t error;
  } cases[] = {
      {2u, -1, 1, invalid_value}, {2u, 0, -1, invalid_value},  {9u, -1, 1, invalid_value},
      {9u, 0, 1, invalid_operation}, {0u, 0, 1, invalid_operation}, {3u, 0, 1, invalid_operation},
      {2u, 8, 9, invalid_value},  {2u, 17, 0, invalid_value},  {2u, 4, 2, no_error},
  };
  const std::uint32_t before = rig.commands();
  for (const auto &row : cases)
    CHECK_EQ(rig.mappings.flush_range(rig.wire(), row.buffer, row.offset, row.length), row.error);
  CHECK_EQ(rig.commands() - before, 1u);
  CHECK_EQ(rig.id(before), av::glmemproto::kCmd_WriteBuffer);
  CHECK_EQ(rig.mappings.unmap(rig.wire(), 2u), no_error);
  CHECK_EQ(rig.commands() - before, 1u);
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, only_persistent_writers_are_flushed)
{ Rig rig;
  const std::uint32_t before = rig.commands();
  rig.mappings.flush_persistent(rig.wire());
  CHECK_EQ(rig.commands(), before);
  CHECK(rig.map(1u, 4, 0, 4, map_write, no_error) != nullptr);
  CHECK(rig.map(2u, 4, 0, 4, map_read | persistent, no_error) != nullptr);
  auto *const three = static_cast<std::uint8_t *>(rig.map(3u, 4, 0, 4, map_write | persistent | coherent, no_error));
  CHECK(three != nullptr);
  CHECK(rig.map(4u, 4, 0, 4, map_write | persistent | explicit_flush, no_error) != nullptr);
  const std::uint32_t flushed = rig.commands();
  rig.mappings.flush_persistent(rig.wire());
  CHECK_EQ(rig.commands(), flushed);
  three[0] = 0x31u;
  rig.mappings.flush_persistent(rig.wire());
  CHECK_EQ(rig.commands() - flushed, 1u);
  CHECK_EQ(rig.id(flushed), av::glmemproto::kCmd_WriteBuffer);
  CHECK_EQ(rig.mappings.flush_range(rig.wire(), 4u, 0, 1), no_error);
  CHECK_EQ(rig.commands() - flushed, 2u);
  rig.mappings.flush_persistent(rig.wire());
  CHECK_EQ(rig.commands() - flushed, 2u);
  three[1] = 0x32u;
  rig.mappings.flush_persistent(rig.wire());
  CHECK_EQ(rig.commands() - flushed, 3u);
  char            bytes[512];
  av::StateWriter writer(bytes, sizeof bytes);
  rig.mappings.report(writer);
  CHECK(std::strstr(writer.dump(), "mappings/0 held=4 persistent_writers=2\n") == writer.dump());
  CHECK(std::strstr(writer.dump(),
                    "mappings/0/mapping/2 buffer=3 offset=0 length=4 access=0x00000000000000C2 seen=true "
                    "stale=false") != nullptr);
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, sub_data_is_refused_into_immutable_storage_without_dynamic_storage_and_into_a_non_persistent_map)
{ Rig rig;
  constexpr std::uint32_t dynamic_storage = 0x0100u;
  CHECK(!rig.mappings.refuses_subdata(rig.wire(), 1u));
  rig.mappings.keep_flags(2u, dynamic_storage | persistent | map_write);
  CHECK(!rig.mappings.refuses_subdata(rig.wire(), 2u));
  rig.mappings.keep_flags(3u, persistent | map_write);
  CHECK(rig.mappings.refuses_subdata(rig.wire(), 3u));
  rig.mappings.keep_flags(3u, dynamic_storage);
  CHECK(!rig.mappings.refuses_subdata(rig.wire(), 3u));
  CHECK(rig.map(4u, 8, 0, 8, map_write, no_error) != nullptr);
  CHECK(rig.mappings.refuses_subdata(rig.wire(), 4u));
  CHECK_EQ(rig.mappings.unmap(rig.wire(), 4u), no_error);
  CHECK(!rig.mappings.refuses_subdata(rig.wire(), 4u));
  CHECK(rig.map(5u, 8, 0, 8, map_write | persistent | coherent, no_error) != nullptr);
  CHECK(!rig.mappings.refuses_subdata(rig.wire(), 5u));
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, forget_and_release_give_up_ranges_without_writing)
{ Rig rig;
  CHECK(rig.map(1u, 4, 0, 4, map_write | persistent, no_error) != nullptr);
  CHECK(rig.map(2u, 4, 0, 4, map_write, no_error) != nullptr);
  auto *const three = static_cast<std::uint8_t *>(rig.map(3u, 4, 0, 4, map_write | persistent, no_error));
  CHECK(three != nullptr);
  const std::uint32_t before = rig.commands();
  rig.mappings.forget(1, nullptr);
  const std::uint32_t deleted[] = {0u, 9u, 1u, 2u};
  rig.mappings.forget(0, deleted);
  CHECK_EQ(rig.mappings.held(), 3u);
  rig.mappings.forget(4, deleted);
  CHECK_EQ(rig.mappings.held(), 1u);
  CHECK(rig.mappings.pointer_of(3u) != nullptr);
  CHECK(rig.mappings.invariants_hold());
  three[2] = 0x33u;
  rig.mappings.order_persistent(rig.wire());
  CHECK_EQ(rig.commands() - before, 1u);
  rig.mappings.release();
  CHECK_EQ(rig.mappings.held(), 0u);
  CHECK(rig.mappings.invariants_hold());
  rig.mappings.order_persistent(rig.wire());
  CHECK_EQ(rig.commands() - before, 1u); }

TEST(mapped_buffers, what_a_new_store_depends_on_is_a_map_or_storage_flags_and_once_taken_it_ends_both_unwritten)
{ Rig rig;
  auto *const ended = static_cast<std::uint8_t *>(rig.map(3u, 8, 0, 8, map_write, no_error));
  auto *const other = static_cast<std::uint8_t *>(rig.map(4u, 8, 0, 8, map_write, no_error));
  CHECK(ended != nullptr && other != nullptr);
  if (ended == nullptr || other == nullptr) return;
  rig.mappings.keep_flags(1u, map_write | persistent | coherent);
  std::memset(ended, 0x5A, 8u);
  CHECK(rig.mappings.holds(1u));
  CHECK(rig.mappings.holds(3u));
  CHECK(!rig.mappings.holds(5u));
  CHECK(!rig.mappings.holds(0u));
  const std::uint32_t mark = rig.commands();
  std::uint64_t       known = 0u;
  rig.mappings.replace(3u, 16, false);
  CHECK_EQ(rig.commands(), mark);
  CHECK(rig.mappings.pointer_of(3u) == nullptr);
  CHECK(!rig.mappings.holds(3u));
  CHECK(!rig.mappings.holds_for_sharer(3u));
  CHECK(rig.shadows.size_of(3u, known));
  CHECK_EQ(known, 16u);
  CHECK(rig.shadows.fresh(3u));
  CHECK_EQ(rig.mappings.unmap(rig.wire(), 3u), invalid_operation);
  CHECK_EQ(rig.commands(), mark);
  rig.mappings.replace(1u, 32, true);
  std::int64_t value = 0;
  CHECK(!rig.mappings.map_state(rig.wire(), 1u, MappedBuffers::gl_buffer_storage_flags, value));
  CHECK(!rig.mappings.holds(1u));
  CHECK(rig.shadows.size_of(1u, known));
  CHECK_EQ(known, 32u);
  CHECK(!rig.shadows.fresh(1u));
  rig.mappings.replace(5u, 8, false);
  CHECK(rig.shadows.fresh(5u));
  CHECK(rig.mappings.pointer_of(4u) == other);
  CHECK_EQ(rig.mappings.held(), 1u);
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, what_a_context_sharing_the_buffers_ends_is_dropped_unwritten_when_this_context_next_uses_its_maps)
{ Rig rig;
  auto *const ended = static_cast<std::uint8_t *>(rig.map(1u, 8, 0, 8, map_write, no_error));
  auto *const writer = static_cast<std::uint8_t *>(rig.map(2u, 8, 0, 8, map_write | persistent | coherent, no_error));
  auto *const stays = static_cast<std::uint8_t *>(rig.map(5u, 8, 0, 8, map_write | persistent | coherent, no_error));
  CHECK(ended != nullptr && writer != nullptr && stays != nullptr);
  if (ended == nullptr || writer == nullptr || stays == nullptr) return;
  rig.mappings.keep_flags(3u, map_write);
  rig.mappings.keep_flags(5u, map_write | persistent | coherent);
  CHECK(rig.mappings.holds_for_sharer(1u));
  CHECK(rig.mappings.holds_for_sharer(3u));
  CHECK(!rig.mappings.holds_for_sharer(4u));
  CHECK(!rig.mappings.holds_for_sharer(0u));
  std::memset(ended, 0x5A, 8u);
  std::memset(writer, 0x5B, 8u);
  std::memset(stays, 0x5C, 8u);
  rig.context_rig.trace().clear();
  CHECK_STATUS(rig.mappings.end_for_sharer(1u), Status::ok);
  CHECK_STATUS(rig.mappings.end_for_sharer(2u), Status::ok);
  CHECK_STATUS(rig.mappings.end_for_sharer(3u), Status::ok);
  CHECK_STATUS(rig.mappings.end_for_sharer(4u), Status::ok);
  CHECK_STATUS(rig.mappings.end_for_sharer(0u), Status::ok);
  CHECK_EQ(std::strcmp(rig.context_rig.trace().text(), "LlLlLlLlLl"), 0);
  CHECK_EQ(rig.mappings.held(), 3u);
  CHECK(rig.mappings.invariants_hold());
  const std::uint32_t mark = rig.commands();
  rig.mappings.order_persistent(rig.wire());
  CHECK_EQ(rig.commands() - mark, 1u);
  CHECK_EQ(rig.mappings.held(), 1u);
  CHECK(rig.mappings.pointer_of(5u) == stays);
  CHECK(!rig.mappings.holds_for_sharer(1u));
  CHECK(!rig.mappings.holds_for_sharer(2u));
  CHECK(!rig.mappings.holds_for_sharer(3u));
  CHECK(rig.mappings.holds_for_sharer(5u));
  CHECK_EQ(rig.mappings.unmap(rig.wire(), 1u), invalid_operation);
  CHECK_EQ(rig.mappings.unmap(rig.wire(), 2u), invalid_operation);
  CHECK_EQ(rig.commands() - mark, 1u);
  std::int64_t value = 0;
  rig.host().gl_storage_state(MappedBuffers::no_buffer, 0u);
  CHECK(!rig.mappings.map_state(rig.wire(), 3u, MappedBuffers::gl_buffer_storage_flags, value));
  CHECK_EQ(rig.commands() - mark, 2u);
  CHECK(!rig.mappings.refuses_subdata(rig.wire(), 3u));
  CHECK(rig.mappings.map_state(rig.wire(), 5u, MappedBuffers::gl_buffer_storage_flags, value));
  CHECK_EQ(rig.commands() - mark, 2u);
  CHECK(rig.mappings.invariants_hold()); }

namespace {

constexpr std::uint32_t any_sent = 0xFFFFFFFFu;

struct SettleRow {
    const char   *name;
    void        (*step)(Rig &rig);
    std::uint32_t sent;
};

const SettleRow settle_rows[] = {
    {"map", [](Rig &rig) { static_cast<void>(rig.map(7u, 8, 0, 8, map_write, no_error)); }, any_sent},
    {"unmap", [](Rig &rig) { CHECK_EQ(rig.mappings.unmap(rig.wire(), 1u), invalid_operation); }, 0u},
    {"flush_range", [](Rig &rig) { CHECK_EQ(rig.mappings.flush_range(rig.wire(), 1u, 0, 4), invalid_operation); }, 0u},
    {"pointer_of", [](Rig &rig) { CHECK(rig.mappings.pointer_of(1u) == nullptr); }, 0u},
    {"map_state",
     [](Rig &rig) {
         std::int64_t value = 1;
         CHECK(rig.mappings.map_state(rig.wire(), 1u, MappedBuffers::gl_buffer_mapped, value));
         CHECK_EQ(value, 0);
     },
     0u},
    {"keep_flags", [](Rig &rig) { rig.mappings.keep_flags(9u, map_write); }, 0u},
    {"refresh_persistent", [](Rig &rig) { rig.mappings.refresh_persistent(rig.wire()); }, 0u},
    {"wrote", [](Rig &rig) { rig.mappings.wrote(9u, 0u, 0u, nullptr); }, 0u},
    {"host_writes", [](Rig &rig) { rig.mappings.host_writes(rig.wire(), 9u); }, 0u},
    {"host_writes_any", [](Rig &rig) { rig.mappings.host_writes_any(rig.wire()); }, 0u},
    {"holds", [](Rig &rig) { CHECK(!rig.mappings.holds(1u)); }, 0u},
    {"replace", [](Rig &rig) { rig.mappings.replace(9u, 8, true); }, 0u},
    {"refuses_subdata", [](Rig &rig) { CHECK(!rig.mappings.refuses_subdata(rig.wire(), 1u)); }, 0u},
    {"flush_persistent", [](Rig &rig) { rig.mappings.flush_persistent(rig.wire()); }, 0u},
    {"order_persistent", [](Rig &rig) { rig.mappings.order_persistent(rig.wire()); }, 0u},
    {"forget",
     [](Rig &rig) {
         const std::uint32_t other = 9u;
         rig.mappings.forget(1, &other);
     },
     0u},
};

}

TEST(mapped_buffers, every_use_of_the_maps_first_drops_what_a_context_sharing_the_buffers_ended)
{ for (const SettleRow &row : settle_rows) {
    Rig rig;
    auto *const ended = static_cast<std::uint8_t *>(rig.map(1u, 8, 0, 8, map_write | persistent | coherent, no_error));
    CHECK(ended != nullptr);
    if (ended == nullptr) return;
    std::memset(ended, 0x5A, 8u);
    CHECK_STATUS(rig.mappings.end_for_sharer(1u), Status::ok);
    CHECK(av::glicd::MappedBuffersProbe::maps(rig.mappings, 1u));
    const std::uint32_t mark = rig.commands();
    row.step(rig);
    const std::uint32_t sent = rig.commands() - mark;
    if (av::glicd::MappedBuffersProbe::maps(rig.mappings, 1u) || (row.sent != any_sent && sent != row.sent))
        av::TestRegistry::instance().record_failure(__FILE__, __LINE__, "%s used the ended map", row.name);
    CHECK(!rig.mappings.holds_for_sharer(1u));
    CHECK(rig.mappings.invariants_hold());
  } }

TEST(mapped_buffers, without_memory_to_show_a_map_or_flags_to_sharers_neither_is_kept)
{ constexpr std::uint32_t one_chunk = 16u;
  const std::uint8_t      zeros[8] = {};
  Rig                     flags;
  void                   *pointer = nullptr;
  for (std::uint32_t buffer = 1u; buffer <= one_chunk; buffer++) {
    flags.shadows.sized(buffer, sizeof zeros);
    flags.shadows.keep(buffer, 0u, sizeof zeros, zeros);
    flags.mappings.keep_mutable(buffer);
    CHECK_EQ(flags.mappings.map(flags.wire(), buffer, 0, 8, map_write, pointer), no_error);
  }
  std::uint32_t failed = 0u;
  bool          shown = false;
  for (std::uint32_t nth = 1u; nth < 16u && !shown; nth++) {
    const std::uint32_t buffer = 100u + nth;
    flags.context_rig.platform().fail_allocation_at(nth);
    flags.mappings.keep_flags(buffer, map_write);
    flags.context_rig.platform().fail_allocation_at(0u);
    std::int64_t value = 0;
    shown = flags.mappings.holds_for_sharer(buffer);
    if (!shown) flags.host().gl_storage_state(MappedBuffers::no_buffer, 0u);
    CHECK_EQ(flags.mappings.map_state(flags.wire(), buffer, MappedBuffers::gl_buffer_storage_flags, value), shown);
    CHECK(flags.mappings.invariants_hold());
    failed += shown ? 0u : 1u;
  }
  CHECK(shown);
  CHECK(failed >= 3u);
  CHECK(!flags.shadows.trusted());
  Rig maps;
  for (std::uint32_t buffer = 1u; buffer <= one_chunk; buffer++) maps.mappings.keep_flags(200u + buffer, map_write);
  maps.shadows.sized(1u, sizeof zeros);
  maps.shadows.keep(1u, 0u, sizeof zeros, zeros);
  maps.mappings.keep_mutable(1u);
  failed = 0u;
  pointer = nullptr;
  for (std::uint32_t nth = 1u; nth < 32u; nth++) {
    maps.context_rig.platform().fail_allocation_at(nth);
    const std::uint32_t refused = maps.mappings.map(maps.wire(), 1u, 0, 8, map_write, pointer);
    maps.context_rig.platform().fail_allocation_at(0u);
    if (refused == no_error) break;
    CHECK_EQ(refused, out_of_memory);
    CHECK(pointer == nullptr);
    CHECK_EQ(maps.mappings.held(), 0u);
    CHECK(!maps.mappings.holds_for_sharer(1u));
    CHECK(maps.mappings.invariants_hold());
    failed++;
  }
  CHECK(failed >= 3u);
  CHECK(pointer != nullptr);
  CHECK(maps.mappings.holds_for_sharer(1u));
  maps.context_rig.platform().fail_allocation_at(1u);
  CHECK_STATUS(maps.mappings.end_for_sharer(1u), Status::no_memory);
  maps.context_rig.platform().fail_allocation_at(0u);
  CHECK(maps.mappings.pointer_of(1u) == pointer);
  CHECK(maps.mappings.invariants_hold()); }

TEST(mapped_buffers, a_non_coherent_persistent_write_is_sent_at_a_barrier_or_fence_and_not_before_each_reader)
{ Rig rig;
  auto *const plain = static_cast<std::uint8_t *>(rig.map(1u, 4, 0, 4, map_write | persistent, no_error));
  auto *const kept = static_cast<std::uint8_t *>(rig.map(2u, 4, 0, 4, map_write | persistent | coherent, no_error));
  CHECK(plain != nullptr && kept != nullptr);
  const std::uint32_t before = rig.commands();
  plain[0] = 0x11u;
  rig.mappings.flush_persistent(rig.wire());
  CHECK_EQ(rig.commands(), before);
  kept[0] = 0x22u;
  rig.mappings.flush_persistent(rig.wire());
  CHECK_EQ(rig.commands() - before, 1u);
  rig.mappings.order_persistent(rig.wire());
  CHECK_EQ(rig.commands() - before, 2u);
  rig.mappings.order_persistent(rig.wire());
  CHECK_EQ(rig.commands() - before, 2u);
  plain[1] = 0x12u;
  kept[1] = 0x23u;
  rig.mappings.order_persistent(rig.wire());
  CHECK_EQ(rig.commands() - before, 4u);
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, a_write_the_icd_sends_reaches_the_persistent_mapping_of_its_range_and_no_write_back_undoes_it)
{ Rig rig;
  auto *const mapped = static_cast<std::uint8_t *>(rig.map(1u, 16, 4, 8, map_write | persistent | coherent, no_error));
  CHECK(mapped != nullptr);
  if (mapped == nullptr) return;
  std::memset(mapped, 0x11, 8u);
  rig.mappings.flush_persistent(rig.wire());
  const std::uint32_t before = rig.commands();
  const std::uint8_t sent[8] = {0xA0u, 0xA1u, 0xA2u, 0xA3u, 0xA4u, 0xA5u, 0xA6u, 0xA7u};
  rig.mappings.wrote(1u, 0u, 6u, sent);
  CHECK_EQ(mapped[0], 0xA4u);
  CHECK_EQ(mapped[1], 0xA5u);
  CHECK_EQ(mapped[2], 0x11u);
  rig.mappings.wrote(1u, 6u, 2u, sent);
  CHECK_EQ(mapped[2], 0xA0u);
  CHECK_EQ(mapped[3], 0xA1u);
  CHECK_EQ(mapped[4], 0x11u);
  rig.mappings.wrote(1u, 10u, 8u, sent + 2);
  CHECK_EQ(mapped[5], 0x11u);
  CHECK_EQ(mapped[6], 0xA2u);
  CHECK_EQ(mapped[7], 0xA3u);
  rig.mappings.wrote(1u, 12u, 4u, sent);
  rig.mappings.wrote(1u, 0u, 4u, sent);
  rig.mappings.wrote(2u, 4u, 4u, sent);
  const std::uint8_t expected[8] = {0xA4u, 0xA5u, 0xA0u, 0xA1u, 0x11u, 0x11u, 0xA2u, 0xA3u};
  CHECK(std::memcmp(mapped, expected, sizeof expected) == 0);
  rig.mappings.flush_persistent(rig.wire());
  rig.mappings.order_persistent(rig.wire());
  CHECK_EQ(rig.commands(), before);
  rig.mappings.wrote(1u, 4u, 2u, nullptr);
  CHECK(std::memcmp(mapped, expected, sizeof expected) == 0);
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers_invariants, fail_for_a_miscount_or_a_broken_mapping)
{ Rig counted;
  CHECK(counted.map(1u, 4, 0, 4, map_write, no_error) != nullptr);
  av::glicd::MappedBuffersProbe::miscount(counted.mappings);
  CHECK(!counted.mappings.invariants_hold());
  Rig broken;
  CHECK(broken.map(1u, 4, 0, 4, map_write, no_error) != nullptr);
  BufferMapping &mapping = av::glicd::MappedBuffersProbe::mapping(broken.mappings, 1u);
  std::uint8_t *const seen = mapping.seen();
  mapping.hold_seen(mapping.at());
  CHECK(!broken.mappings.invariants_hold());
  mapping.hold_seen(seen);
  CHECK(broken.mappings.invariants_hold());
  Rig empty;
  CHECK(empty.mappings.invariants_hold()); }

TEST(mapped_buffers, a_map_that_writes_one_block_keeps_the_blocks_earlier_maps_wrote)
{ Rig                     rig;
  constexpr std::uint32_t unsynchronized = map_write | BufferMapping::map_unsynchronized;
  constexpr std::int64_t  size = 2496, block = 156;
  rig.mappings.refill(5u, size, false);
  std::uint32_t before = rig.commands();
  auto *bytes = static_cast<std::uint8_t *>(rig.map(5u, size, 0, MappedBuffers::whole_buffer, unsynchronized,
                                                    no_error));
  CHECK_EQ(rig.commands(), before);
  for (std::int64_t at = 0; at < block; at++) bytes[at] = 0xA1u;
  CHECK_EQ(rig.mappings.unmap(rig.wire(), 5u), no_error);
  for (std::uint32_t index = 1u; index < 3u; index++) {
    before = rig.commands();
    bytes = static_cast<std::uint8_t *>(rig.map(5u, size, 0, MappedBuffers::whole_buffer, unsynchronized,
                                                no_error));
    CHECK_EQ(rig.commands(), before);
    for (std::uint32_t earlier = 0u; earlier < index; earlier++)
      CHECK_EQ(bytes[earlier * block + block - 1], 0xA1u + earlier);
    for (std::int64_t at = 0; at < block; at++) bytes[index * block + at] = static_cast<std::uint8_t>(0xA1u + index);
    before = rig.commands();
    CHECK_EQ(rig.mappings.unmap(rig.wire(), 5u), no_error);
    CHECK_EQ(rig.commands() - before, 1u);
    CHECK_EQ(rig.id(before), av::glmemproto::kCmd_WriteBuffer);
  }
  CHECK(rig.mappings.invariants_hold());
  CHECK(rig.shadows.invariants_hold()); }

TEST(mapped_buffers, map_state_answers_from_the_guests_map)
{ Rig rig;
  constexpr std::uint32_t mapped_name = MappedBuffers::gl_buffer_mapped, flags = MappedBuffers::gl_buffer_access_flags,
                          offset = MappedBuffers::gl_buffer_map_offset, length = MappedBuffers::gl_buffer_map_length,
                          access = MappedBuffers::gl_buffer_access;
  std::int64_t value = -1;
  CHECK(rig.mappings.map_state(rig.wire(), 6u, mapped_name, value));
  CHECK_EQ(value, 0);
  CHECK(rig.mappings.map_state(rig.wire(), 6u, flags, value));
  CHECK_EQ(value, 0);
  CHECK(rig.mappings.map_state(rig.wire(), 6u, length, value));
  CHECK_EQ(value, 0);
  CHECK(rig.mappings.map_state(rig.wire(), 0u, access, value));
  CHECK_EQ(value, MappedBuffers::gl_read_write);

  CHECK(rig.map(6u, 64, 16, 24, map_write | explicit_flush, no_error) != nullptr);
  CHECK(rig.mappings.map_state(rig.wire(), 6u, mapped_name, value));
  CHECK_EQ(value, 1);
  CHECK(rig.mappings.map_state(rig.wire(), 6u, flags, value));
  CHECK_EQ(value, static_cast<std::int64_t>(map_write | explicit_flush));
  CHECK(rig.mappings.map_state(rig.wire(), 6u, offset, value));
  CHECK_EQ(value, 16);
  CHECK(rig.mappings.map_state(rig.wire(), 6u, length, value));
  CHECK_EQ(value, 24);
  CHECK(rig.mappings.map_state(rig.wire(), 6u, access, value));
  CHECK_EQ(value, MappedBuffers::gl_write_only);
  CHECK(rig.mappings.map_state(rig.wire(), 7u, mapped_name, value));
  CHECK_EQ(value, 0);

  CHECK(rig.map(7u, 8, 0, 8, map_read, no_error) != nullptr);
  CHECK(rig.mappings.map_state(rig.wire(), 7u, access, value));
  CHECK_EQ(value, MappedBuffers::gl_read_only);
  CHECK(rig.map(8u, 8, 0, 8, map_read | map_write, no_error) != nullptr);
  CHECK(rig.mappings.map_state(rig.wire(), 8u, access, value));
  CHECK_EQ(value, MappedBuffers::gl_read_write);

  value = 42;
  CHECK(!rig.mappings.map_state(rig.wire(), 6u, MappedBuffers::gl_buffer_size, value));
  CHECK_EQ(value, 42);
  CHECK_EQ(rig.mappings.unmap(rig.wire(), 6u), no_error);
  CHECK(rig.mappings.map_state(rig.wire(), 6u, mapped_name, value));
  CHECK_EQ(value, 0); }

namespace {

constexpr std::uint32_t sliced_storage = persistent | map_write | map_read;

struct SlicedRig {
    GlContextRig   context_rig;
    GuestGlContext context{context_rig.connection(), context_rig.platform(), context_rig.send_lock(),
                           context_rig.groups(), context_rig.lines(), context_rig.extensions(), context_rig.handles(), 1,
                           GlContextOptions()};
    BufferShadows  shadows{context_rig.platform()};
    MappedBuffers  mappings{context_rig.platform(), shadows, context.slices(), context_rig.groups().lock(),
                           context_rig.lines()};

    SlicedRig()
    {
        context_rig.host().gl_make("renderer", "4.6");
        context_rig.host().gl_slices(1u);
        CHECK_STATUS(context.make(), Status::ok);
        context_rig.host().blob_import(0u, 0x0000700000000100ull);
        context_rig.host().gl_slices(1u);
        CHECK_STATUS(context.slices().place(*context.wire(), 1u, 4096u, sliced_storage, nullptr), Status::ok);
    }
    av::ClientTransport &wire() { return *context.wire(); }
};

}

TEST(mapped_buffers, a_buffer_the_gpu_shares_with_the_guest_is_mapped_marked_and_unmapped_through_its_slice)
{ SlicedRig rig;
  void *pointer = nullptr;
  CHECK_EQ(rig.mappings.map(rig.wire(), 1u, 0, 128, map_write | persistent | explicit_flush, pointer), no_error);
  CHECK(pointer != nullptr);
  CHECK(rig.mappings.pointer_of(1u) == pointer);
  CHECK_EQ(rig.mappings.held(), 0u);
  CHECK_EQ(rig.mappings.flush_range(rig.wire(), 1u, 0, 16), no_error);
  CHECK_EQ(rig.mappings.flush_range(rig.wire(), 1u, 120, 16), invalid_value);
  CHECK_EQ(rig.mappings.unmap(rig.wire(), 1u), no_error);
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, map_state_answers_a_sliced_buffers_storage_flags_and_its_map)
{ SlicedRig rig;
  constexpr std::uint32_t storage_flags = MappedBuffers::gl_buffer_storage_flags,
                          mapped_name = MappedBuffers::gl_buffer_mapped, offset = MappedBuffers::gl_buffer_map_offset,
                          length = MappedBuffers::gl_buffer_map_length;
  std::int64_t value = -1;
  CHECK(rig.mappings.map_state(rig.wire(), 1u, storage_flags, value));
  CHECK_EQ(value, static_cast<std::int64_t>(sliced_storage));
  value = -1;
  CHECK(rig.mappings.map_state(rig.wire(), 0u, storage_flags, value));
  CHECK_EQ(value, -1);
  value = -1;
  rig.context_rig.host().gl_storage_state(MappedBuffers::no_buffer, 0u);
  CHECK(!rig.mappings.map_state(rig.wire(), 9u, storage_flags, value));
  CHECK_EQ(value, -1);
  CHECK(rig.mappings.map_state(rig.wire(), 1u, mapped_name, value));
  CHECK_EQ(value, 0);
  void *pointer = nullptr;
  CHECK_EQ(rig.mappings.map(rig.wire(), 1u, 16, 64, map_write | persistent, pointer), no_error);
  CHECK(rig.mappings.map_state(rig.wire(), 1u, mapped_name, value));
  CHECK_EQ(value, 1);
  CHECK(rig.mappings.map_state(rig.wire(), 1u, offset, value));
  CHECK_EQ(value, 16);
  CHECK(rig.mappings.map_state(rig.wire(), 1u, length, value));
  CHECK_EQ(value, 64); }

TEST(mapped_buffers, a_persistent_read_mapping_is_read_again_and_other_mappings_are_left_alone)
{ Rig rig;
  CHECK(rig.map(1u, 4, 0, 4, map_write, no_error) != nullptr);
  CHECK(rig.map(2u, 4, 0, 4, map_read | persistent, no_error) != nullptr);
  CHECK(rig.map(3u, 4, 0, 4, map_write | persistent, no_error) != nullptr);
  const std::uint32_t before = rig.commands();
  rig.mappings.refresh_persistent(rig.wire());
  CHECK_EQ(rig.commands() - before, 1u);
  CHECK_EQ(rig.id(before), ids::kCmd_glGetNamedBufferSubData);
  CHECK_EQ(rig.mappings.held(), 3u); }

TEST(mapped_buffers, a_command_the_host_runs_into_a_buffer_gets_the_clients_writes_first_and_then_only_changes)
{ Rig rig;
  auto *const kept = static_cast<std::uint8_t *>(rig.map(1u, 16, 0, 16, map_write | persistent | coherent, no_error));
  auto *const plain = static_cast<std::uint8_t *>(rig.map(2u, 16, 0, 16, map_write, no_error));
  CHECK(kept != nullptr && plain != nullptr);
  if (kept == nullptr || plain == nullptr) return;
  std::uint8_t zeros[16] = {};
  rig.shadows.keep(3u, 0u, sizeof zeros, zeros);
  kept[0] = 0x11u;
  plain[0] = 0x22u;
  std::uint32_t before = rig.commands();
  rig.mappings.host_writes(rig.wire(), 1u);
  CHECK_EQ(rig.commands() - before, 1u);
  rig.mappings.host_writes(rig.wire(), 2u);
  rig.mappings.host_writes(rig.wire(), 3u);
  rig.mappings.host_writes(rig.wire(), 0u);
  CHECK_EQ(rig.commands() - before, 1u);
  CHECK(rig.shadows.covering(3u, 0u, 1u) == nullptr);
  CHECK(av::glicd::MappedBuffersProbe::mapping(rig.mappings, 1u).stale());
  CHECK(av::glicd::MappedBuffersProbe::mapping(rig.mappings, 2u).stale());
  kept[1] = 0x12u;
  kept[3] = 0x13u;
  before = rig.commands();
  rig.mappings.flush_persistent(rig.wire());
  CHECK_EQ(rig.commands() - before, 2u);
  rig.host().gl_bytes(nullptr, 0u);
  rig.mappings.refresh_persistent(rig.wire());
  CHECK_EQ(rig.commands() - before, 3u);
  CHECK_EQ(rig.id(before + 2u), ids::kCmd_glGetNamedBufferSubData);
  CHECK(!av::glicd::MappedBuffersProbe::mapping(rig.mappings, 1u).stale());
  CHECK(av::glicd::MappedBuffersProbe::mapping(rig.mappings, 2u).stale());
  rig.mappings.refresh_persistent(rig.wire());
  CHECK_EQ(rig.commands() - before, 3u);
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, a_command_the_host_runs_into_a_buffer_no_binding_names_touches_every_map)
{ Rig rig;
  auto *const kept = static_cast<std::uint8_t *>(rig.map(1u, 16, 0, 16, map_write | persistent, no_error));
  CHECK(rig.map(2u, 16, 0, 16, map_read | persistent, no_error) != nullptr);
  CHECK(kept != nullptr);
  if (kept == nullptr) return;
  std::uint8_t zeros[16] = {};
  rig.shadows.keep(3u, 0u, sizeof zeros, zeros);
  kept[5] = 0x55u;
  const std::uint32_t before = rig.commands();
  rig.mappings.host_writes_any(rig.wire());
  CHECK_EQ(rig.commands() - before, 1u);
  CHECK_EQ(rig.id(before), av::glmemproto::kCmd_WriteBuffer);
  CHECK_EQ(rig.shadows.held(), 0u);
  CHECK(av::glicd::MappedBuffersProbe::mapping(rig.mappings, 1u).stale());
  CHECK(av::glicd::MappedBuffersProbe::mapping(rig.mappings, 2u).stale());
  rig.host().gl_bytes(nullptr, 0u);
  rig.host().gl_bytes(nullptr, 0u);
  rig.mappings.refresh_persistent(rig.wire());
  CHECK_EQ(rig.commands() - before, 3u);
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, a_map_with_no_memory_for_what_the_client_saw_is_out_of_memory_and_holds_nothing)
{ Rig          rig;
  std::uint8_t zeros[16] = {};
  rig.shadows.sized(5u, sizeof zeros);
  rig.shadows.keep(5u, 0u, sizeof zeros, zeros);
  rig.mappings.keep_flags(5u, map_write | persistent | coherent);
  const std::uint32_t before = rig.commands();
  std::uint32_t       failed = 0u;
  void               *pointer = nullptr;
  for (std::uint32_t nth = 1u; nth < 16u; nth++) {
    rig.context_rig.platform().fail_allocation_at(nth);
    pointer = reinterpret_cast<void *>(0x1u);
    const std::uint32_t error = rig.mappings.map(rig.wire(), 5u, 0, 16, map_write | persistent | coherent, pointer);
    if (error == no_error) break;
    CHECK_EQ(error, out_of_memory);
    CHECK(pointer == nullptr);
    CHECK_EQ(rig.mappings.held(), 0u);
    CHECK(rig.mappings.invariants_hold());
    failed++;
  }
  rig.context_rig.platform().fail_allocation_at(0u);
  CHECK(failed >= 2u);
  CHECK(pointer != nullptr);
  CHECK_EQ(rig.commands(), before);
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, flags_of_storage_not_waited_on_hold_once_the_host_holds_the_storage_they_describe)
{ Rig rig;
  constexpr std::uint32_t dynamic_storage = 0x0100u, immutable = MappedBuffers::immutable_storage;
  rig.mappings.await_flags(2u, map_write);
  rig.mappings.await_flags(3u, map_write | dynamic_storage);
  rig.mappings.await_flags(4u, map_write);
  rig.mappings.await_flags(5u, map_write);
  rig.mappings.await_flags(0u, map_write);
  CHECK(rig.mappings.holds(2u) && rig.mappings.holds(4u));
  std::uint32_t mark = rig.commands();
  CHECK(!rig.mappings.refuses_subdata(rig.wire(), 3u));
  CHECK_EQ(rig.commands(), mark);
  rig.host().gl_storage_state(immutable, map_write);
  CHECK(rig.mappings.refuses_subdata(rig.wire(), 2u));
  CHECK_EQ(rig.commands() - mark, 1u);
  CHECK_EQ(rig.id(mark), av::glmemproto::kCmd_BufferStorageState);
  CHECK(rig.mappings.refuses_subdata(rig.wire(), 2u));
  CHECK_EQ(rig.commands() - mark, 1u);
  rig.host().gl_storage_state(immutable, map_read);
  CHECK(rig.mappings.refuses_subdata(rig.wire(), 4u));
  std::int64_t value = 0;
  CHECK(rig.mappings.map_state(rig.wire(), 4u, MappedBuffers::gl_buffer_storage_flags, value));
  CHECK_EQ(value, static_cast<std::int64_t>(map_read));
  rig.host().gl_storage_state(MappedBuffers::mutable_storage, 0x0143u);
  CHECK(rig.mappings.map_state(rig.wire(), 5u, MappedBuffers::gl_buffer_storage_flags, value));
  CHECK_EQ(value, static_cast<std::int64_t>(map_read | map_write | dynamic_storage));
  CHECK(!rig.mappings.holds(5u));
  rig.mappings.await_flags(6u, map_write);
  rig.mappings.keep_flags(6u, map_write | dynamic_storage);
  mark = rig.commands();
  CHECK(rig.mappings.map_state(rig.wire(), 6u, MappedBuffers::gl_buffer_storage_flags, value));
  CHECK_EQ(value, static_cast<std::int64_t>(map_write | dynamic_storage));
  CHECK_EQ(rig.commands(), mark);
  rig.mappings.await_flags(7u, map_write);
  rig.context_rig.kmt().withhold_answer_at(1u);
  CHECK(!rig.mappings.refuses_subdata(rig.wire(), 7u));
  CHECK(!rig.mappings.holds(7u));
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, a_store_the_host_refused_leaves_no_size_or_blank_start_once_its_verdict_is_heard)
{ Rig rig;
  rig.mappings.replace(5u, 64, false);
  rig.mappings.await_flags(5u, map_write);
  rig.mappings.replace(6u, 64, false);
  rig.mappings.await_flags(6u, map_write);
  std::uint64_t size = 0u;
  CHECK(rig.shadows.size_of(5u, size) && rig.shadows.fresh(5u));
  rig.host().gl_storage_state(MappedBuffers::mutable_storage, 0x0103u);
  CHECK(!rig.mappings.refuses_subdata(rig.wire(), 5u));
  CHECK(!rig.shadows.size_of(5u, size));
  CHECK(!rig.shadows.fresh(5u));
  rig.host().gl_storage_state(MappedBuffers::immutable_storage, map_write);
  CHECK(rig.mappings.refuses_subdata(rig.wire(), 6u));
  CHECK(rig.shadows.size_of(6u, size) && size == 64u && rig.shadows.fresh(6u));
  CHECK(rig.shadows.invariants_hold());
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, a_map_asks_for_no_access_the_storage_was_not_made_with)
{ Rig rig;
  constexpr std::uint32_t dynamic_storage = 0x0100u;
  constexpr struct {
      std::uint32_t flags;
      std::uint32_t access;
  } refusals[] = {
      {map_write, map_read},
      {map_write, map_read | map_write},
      {map_write, map_write | persistent},
      {map_read | map_write | persistent, map_write | persistent | coherent},
      {map_read | dynamic_storage, map_write},
      {map_read | map_write | coherent, map_read | persistent | coherent},
  };
  std::uint32_t       buffer = 1u;
  const std::uint32_t before = rig.commands();
  for (const auto &row : refusals) {
    rig.mappings.keep_flags(buffer, row.flags);
    void *pointer = reinterpret_cast<void *>(0x1u);
    CHECK_EQ(rig.mappings.map(rig.wire(), buffer, 0, 4, row.access, pointer), invalid_operation);
    CHECK(pointer == nullptr);
    buffer++;
  }
  CHECK_EQ(rig.commands(), before);
  CHECK_EQ(rig.mappings.held(), 0u);
  rig.mappings.keep_flags(10u, map_write);
  CHECK(rig.map(10u, 4, 0, 4, map_write, no_error) != nullptr);
  rig.mappings.keep_flags(11u, map_write | persistent);
  CHECK(rig.map(11u, 4, 0, 4, map_write | persistent, no_error) != nullptr);
  rig.mappings.keep_flags(12u, map_read | map_write | persistent | coherent);
  CHECK(rig.map(12u, 4, 0, 4, map_read | persistent | coherent, no_error) != nullptr);
  rig.mappings.keep_mutable(13u);
  void               *pointer = nullptr;
  const std::uint32_t mark = rig.commands();
  CHECK_EQ(rig.mappings.map(rig.wire(), 13u, 0, 4, map_read | persistent, pointer), invalid_operation);
  CHECK_EQ(rig.mappings.map(rig.wire(), 13u, 0, 4, map_write | persistent | coherent, pointer), invalid_operation);
  CHECK_EQ(rig.commands(), mark);
  CHECK(rig.map(13u, 4, 0, 4, map_read | map_write, no_error) != nullptr);
  CHECK_EQ(rig.mappings.held(), 4u);
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, flags_not_yet_judged_are_heard_before_a_map_and_a_refused_store_maps_as_the_host_holds_it)
{ Rig  rig;
  void *pointer = nullptr;
  rig.mappings.await_flags(1u, map_write);
  rig.host().gl_storage_state(MappedBuffers::immutable_storage, map_write);
  std::uint32_t mark = rig.commands();
  CHECK_EQ(rig.mappings.map(rig.wire(), 1u, 0, 4, map_read, pointer), invalid_operation);
  CHECK_EQ(rig.commands() - mark, 1u);
  CHECK_EQ(rig.id(mark), av::glmemproto::kCmd_BufferStorageState);
  rig.mappings.await_flags(2u, map_write);
  rig.host().gl_storage_state(MappedBuffers::mutable_storage, 0x0143u);
  mark = rig.commands();
  CHECK(rig.map(2u, 4, 0, 4, map_read, no_error) != nullptr);
  CHECK_EQ(rig.id(mark), av::glmemproto::kCmd_BufferStorageState);
  CHECK_EQ(rig.id(mark + 1u), ids::kCmd_glGetNamedBufferParameteri64v);
  std::int64_t value = 0;
  CHECK(rig.mappings.map_state(rig.wire(), 2u, MappedBuffers::gl_buffer_storage_flags, value));
  CHECK_EQ(value, static_cast<std::int64_t>(map_read | map_write | 0x0100u));
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, storage_the_icd_did_not_see_made_is_asked_once_and_known_until_a_store_or_delete_ends_it)
{ using av::glicd::MappedBuffersProbe;
  Rig           rig;
  void         *pointer = nullptr;
  std::uint32_t mark = rig.commands();
  rig.host().gl_storage_state(MappedBuffers::no_buffer, 0u);
  CHECK_EQ(rig.mappings.map(rig.wire(), 7u, 0, 4, map_write, pointer), invalid_operation);
  CHECK_EQ(rig.commands() - mark, 1u);
  CHECK_EQ(rig.id(mark), av::glmemproto::kCmd_BufferStorageState);
  rig.host().gl_storage_state(5u, map_read | map_write);
  CHECK_EQ(rig.mappings.map(rig.wire(), 7u, 0, 4, map_write, pointer), invalid_operation);
  CHECK(!MappedBuffersProbe::knows(rig.mappings, 7u));
  mark = rig.commands();
  CHECK(rig.map(8u, 4, 0, 4, map_write, no_error) != nullptr);
  CHECK_EQ(rig.id(mark), av::glmemproto::kCmd_BufferStorageState);
  CHECK_EQ(rig.mappings.unmap(rig.wire(), 8u), no_error);
  CHECK(!rig.mappings.holds(8u));
  CHECK(!rig.mappings.holds_for_sharer(8u));
  mark = rig.commands();
  CHECK_EQ(rig.mappings.map(rig.wire(), 8u, 0, 4, map_read | persistent, pointer), invalid_operation);
  rig.mappings.refill(8u, 4, true);
  CHECK_EQ(rig.mappings.map(rig.wire(), 8u, 0, 4, map_read | persistent, pointer), invalid_operation);
  CHECK_EQ(rig.commands(), mark);
  rig.mappings.replace(8u, 4, true);
  CHECK(!MappedBuffersProbe::knows(rig.mappings, 8u));
  rig.host().gl_storage_state(MappedBuffers::immutable_storage, map_read | 0x0100u);
  CHECK_EQ(rig.mappings.map(rig.wire(), 8u, 0, 4, map_write, pointer), invalid_operation);
  CHECK(rig.mappings.holds(8u) && rig.mappings.holds_for_sharer(8u));
  rig.mappings.keep_mutable(9u);
  CHECK(!rig.mappings.holds(9u) && !rig.mappings.holds_for_sharer(9u));
  CHECK_STATUS(rig.mappings.end_for_sharer(9u), Status::ok);
  CHECK(MappedBuffersProbe::knows(rig.mappings, 9u));
  std::int64_t value = 0;
  mark = rig.commands();
  rig.host().gl_storage_state(MappedBuffers::no_buffer, 0u);
  CHECK(!rig.mappings.map_state(rig.wire(), 9u, MappedBuffers::gl_buffer_storage_flags, value));
  CHECK_EQ(rig.id(mark), av::glmemproto::kCmd_BufferStorageState);
  CHECK(!MappedBuffersProbe::knows(rig.mappings, 9u));
  rig.mappings.keep_mutable(10u);
  const std::uint32_t deleted[] = {10u};
  rig.mappings.forget(1, deleted);
  CHECK(!MappedBuffersProbe::knows(rig.mappings, 10u));
  rig.mappings.keep_mutable(11u);
  rig.mappings.keep_flags(11u, map_write);
  CHECK(rig.mappings.holds(11u));
  CHECK(rig.mappings.map_state(rig.wire(), 11u, MappedBuffers::gl_buffer_storage_flags, value));
  CHECK_EQ(value, static_cast<std::int64_t>(map_write));
  rig.mappings.keep_mutable(11u);
  CHECK(!rig.mappings.holds(11u) && MappedBuffersProbe::knows(rig.mappings, 11u));
  rig.mappings.keep_mutable(0u);
  CHECK(!MappedBuffersProbe::knows(rig.mappings, 0u));
  CHECK(rig.mappings.invariants_hold());
  rig.mappings.release();
  CHECK(!MappedBuffersProbe::knows(rig.mappings, 11u));
  CHECK(rig.mappings.invariants_hold());
  Rig lost;
  lost.context_rig.kmt().withhold_answer_at(1u);
  CHECK_EQ(lost.mappings.map(lost.wire(), 3u, 0, 4, map_write, pointer), invalid_operation);
  CHECK(!MappedBuffersProbe::knows(lost.mappings, 3u)); }

TEST(mapped_buffers, a_data_store_leaves_storage_known_mutable_and_counts_as_mutable_only_where_nothing_was_shared)
{ using av::glicd::MappedBuffersProbe;
  Rig rig;
  rig.mappings.refill(3u, 16, false);
  CHECK(MappedBuffersProbe::knows(rig.mappings, 3u));
  CHECK(!rig.mappings.holds(3u));
  rig.shadows.distrust();
  rig.mappings.refill(5u, 16, false);
  CHECK(!MappedBuffersProbe::knows(rig.mappings, 5u));
  rig.mappings.keep_mutable(6u);
  rig.mappings.refill(6u, 16, false);
  CHECK(MappedBuffersProbe::knows(rig.mappings, 6u));
  rig.mappings.replace(6u, 16, false);
  CHECK(!MappedBuffersProbe::knows(rig.mappings, 6u));
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, mutable_storage_without_memory_to_note_it_or_show_it_to_sharers_is_not_known)
{ Rig           rig;
  std::uint32_t failed = 0u;
  bool          known = false;
  for (std::uint32_t nth = 1u; nth < 16u && !known; nth++) {
    rig.context_rig.platform().fail_allocation_at(nth);
    rig.mappings.keep_mutable(20u + nth);
    rig.context_rig.platform().fail_allocation_at(0u);
    known = av::glicd::MappedBuffersProbe::knows(rig.mappings, 20u + nth);
    failed += known ? 0u : 1u;
    CHECK(rig.mappings.invariants_hold());
  }
  CHECK(known);
  CHECK(failed >= 2u); }

TEST(mapped_buffers, flags_of_storage_not_waited_on_are_not_kept_without_memory_to_note_that)
{ Rig rig;
  std::uint32_t failed = 0u;
  bool          kept = false;
  for (std::uint32_t nth = 1u; nth < 16u && !kept; nth++) {
    rig.context_rig.platform().fail_allocation_at(nth);
    rig.mappings.await_flags(10u + nth, map_write);
    rig.context_rig.platform().fail_allocation_at(0u);
    kept = rig.mappings.holds(10u + nth);
    failed += kept ? 0u : 1u;
    CHECK(rig.mappings.invariants_hold());
  }
  CHECK(kept);
  CHECK(failed >= 2u);
  CHECK(!rig.shadows.trusted()); }

TEST(mapped_buffers, a_memory_objects_store_is_never_mapped_and_is_asked_about_once)
{ using av::glicd::MappedBuffersProbe;
  Rig           rig;
  void         *pointer = reinterpret_cast<void *>(0x1u);
  std::uint32_t mark = rig.commands();
  rig.host().gl_storage_state(MappedBuffers::memory_storage, 0u, 64u);
  CHECK_EQ(rig.mappings.map(rig.wire(), 3u, 0, 16, map_write, pointer), invalid_operation);
  CHECK(pointer == nullptr);
  CHECK_EQ(rig.commands() - mark, 1u);
  CHECK(MappedBuffersProbe::knows(rig.mappings, 3u));
  mark = rig.commands();
  CHECK_EQ(rig.mappings.map(rig.wire(), 3u, 0, 16, map_read, pointer), invalid_operation);
  std::int64_t value = 7;
  CHECK(!rig.mappings.map_state(rig.wire(), 3u, MappedBuffers::gl_buffer_storage_flags, value));
  CHECK_EQ(value, 7);
  CHECK_EQ(rig.commands(), mark);
  CHECK_EQ(rig.mappings.held(), 0u);
  rig.mappings.keep_mutable(3u);
  CHECK(rig.map(3u, 64, 0, 16, map_write, no_error) != nullptr);
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, pinned_memory_is_storage_as_buffer_data_makes_it_and_its_size_comes_with_its_state)
{ using av::glicd::MappedBuffersProbe;
  Rig                 rig;
  const std::uint32_t mark = rig.commands();
  rig.host().gl_storage_state(MappedBuffers::pinned_storage, 0x0103u, 32u);
  rig.host().gl_bytes(nullptr, 0u);
  void *pointer = nullptr;
  CHECK_EQ(rig.mappings.map(rig.wire(), 4u, 16, 16, map_read | map_write, pointer), no_error);
  CHECK(pointer != nullptr);
  CHECK_EQ(rig.commands() - mark, 2u);
  CHECK_EQ(rig.id(mark), av::glmemproto::kCmd_BufferStorageState);
  CHECK_EQ(rig.id(mark + 1u), ids::kCmd_glGetNamedBufferSubData);
  std::uint64_t size = 0u;
  CHECK(rig.shadows.size_of(4u, size) && size == 32u);
  std::int64_t value = 0;
  CHECK(rig.mappings.map_state(rig.wire(), 4u, MappedBuffers::gl_buffer_storage_flags, value));
  CHECK_EQ(value, 0x0103);
  CHECK_EQ(rig.mappings.unmap(rig.wire(), 4u), no_error);
  CHECK(MappedBuffersProbe::knows(rig.mappings, 4u));
  CHECK_EQ(rig.mappings.map(rig.wire(), 4u, 0, 16, map_write | persistent, pointer), invalid_operation);
  CHECK(rig.mappings.invariants_hold()); }

TEST(mapped_buffers, a_store_the_host_refused_is_not_taken_even_where_the_storage_it_left_has_the_same_flags)
{ Rig rig;
  rig.mappings.replace(5u, 64, false);
  rig.mappings.await_flags(5u, map_write);
  rig.host().gl_storage_state(MappedBuffers::immutable_storage, map_write, 16u, 1u);
  CHECK(rig.mappings.refuses_subdata(rig.wire(), 5u));
  std::uint64_t size = 0u;
  CHECK(!rig.shadows.size_of(5u, size));
  CHECK(!rig.shadows.fresh(5u));
  rig.mappings.replace(6u, 64, false);
  rig.mappings.await_flags(6u, map_write);
  rig.host().gl_storage_state(MappedBuffers::immutable_storage, map_write, 64u, 0u);
  CHECK(rig.mappings.refuses_subdata(rig.wire(), 6u));
  CHECK(rig.shadows.size_of(6u, size) && size == 64u && rig.shadows.fresh(6u));
  rig.mappings.replace(7u, 64, false);
  rig.mappings.await_flags(7u, map_write);
  rig.host().gl_storage_state(MappedBuffers::immutable_storage, map_write | 0x0100u, 64u, 0u);
  CHECK(!rig.mappings.refuses_subdata(rig.wire(), 7u));
  CHECK(!rig.shadows.size_of(7u, size));
  CHECK(rig.shadows.invariants_hold());
  CHECK(rig.mappings.invariants_hold()); }
