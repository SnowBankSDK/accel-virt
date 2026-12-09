#include "core/support/status.hpp"
#include "core/trace/state_writer.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/gl_context_rig.hpp"
#include "harness/icd/gl_transfer_host.hpp"
#include "harness/platform/mock_platform.hpp"
#include "icd/common/open_mappings.hpp"
#include "icd/opengl/buffer_map_transfer.hpp"
#include "icd/opengl/buffer_mapping.hpp"
#include "icd/opengl/buffer_shadows.hpp"
#include "icd/opengl/guest_gl_context.hpp"
#include "proto/client/client_blob_arena.hpp"
#include "proto/client/transfer_room.hpp"
#include "proto/submission/blob_import_answer.hpp"
#include "proto/submission/command_header.hpp"
#include "proto/wire/wire_reader.hpp"

#include "gl_dispatch_client.h"
#include "gl_protocol_ids.h"

#include <cstdint>
#include <cstring>
#include <vector>

using av::GlContextOptions;
using av::GlContextRig;
using av::Status;
using av::glicd::BufferMapping;
using av::glicd::BufferMapTransfer;
using av::glicd::BufferShadows;
using av::glicd::GuestGlContext;
namespace ids = av::glproto;

namespace {

constexpr std::uint32_t read_only = BufferMapping::map_read;
constexpr std::uint32_t write_only = BufferMapping::map_write;
constexpr std::uint32_t read_write = BufferMapping::map_read | BufferMapping::map_write;
constexpr std::uint32_t explicit_write = BufferMapping::map_write | BufferMapping::map_flush_explicit;
constexpr std::uint32_t invalidating = BufferMapping::map_write | BufferMapping::map_invalidate_range;
constexpr std::uint32_t persistent = BufferMapping::map_persistent, coherent = BufferMapping::map_coherent;
constexpr std::uint32_t coherent_write = persistent | coherent | write_only;
constexpr std::uint32_t kept_read_write = persistent | read_write | BufferMapping::map_flush_explicit;
constexpr std::uint32_t buffer = 7u;
constexpr std::uint8_t  inline_mode = 1u, blob_mode = 3u;

struct Write {
    std::uint64_t buffer = 0u;
    std::uint64_t offset = 0u;
    std::uint64_t size = 0u;
    std::uint8_t  mode = 0u;
    std::uint64_t lease = 0u;
    std::uint8_t  first = 0u;
};

struct Rig {
    GlContextRig   context_rig;
    GuestGlContext context{context_rig.connection(), context_rig.platform(), context_rig.send_lock(),
                           context_rig.groups(), context_rig.lines(), context_rig.extensions(),
                           context_rig.handles(), 1, GlContextOptions()};
    BufferShadows  shadows{context_rig.platform()};
    av::icd::OpenMappings<BufferMapping> mappings{context_rig.platform()};
    BufferMapTransfer                    transfer{context_rig.platform(), shadows};
    BufferMapping                       *mapping = nullptr;

    Rig()
    {
        context_rig.host().gl_made("renderer", "4.6");
        CHECK_STATUS(context.make(), Status::ok);
    }
    ~Rig()
    {
        if (mapping != nullptr) close();
    }
    Status map(std::uint32_t name, std::uint64_t offset, std::uint64_t length, std::uint32_t access)
    {
        mapping = nullptr;
        BufferMapping *staged = nullptr;
        const Status   made = mappings.stage(BufferMapping(name, offset, length, access), staged);
        if (made != Status::ok) return made;
        const Status started = transfer.start(wire(), *staged);
        if (started != Status::ok) {
            mappings.close(*staged);
            return started;
        }
        mapping = staged;
        return Status::ok;
    }
    void write_back() { transfer.write_back(wire(), *mapping); }
    void refresh() { transfer.refresh(wire(), *mapping); }
    void flush(std::uint64_t offset, std::uint64_t length) { transfer.flush(wire(), *mapping, offset, length); }
    void close()
    {
        transfer.close(*mapping);
        mappings.close(*mapping);
        mapping = nullptr;
    }
    std::uint64_t read_bytes() { return wire().room().inline_read(); }
    std::uint64_t inline_write_bytes() { return wire().room().inline_write(); }
    av::ScriptedHost    &host() { return context_rig.host(); }
    av::MockKmt         &kmt() { return context_rig.kmt(); }
    av::ClientTransport &wire() { return *context.wire(); }
    std::uint32_t        commands()
    {
        context.flush();
        return kmt().commands();
    }
    std::uint32_t        id(std::uint32_t index)
    {
        context.flush();
        return kmt().command_id(index);
    }
    av::WireReader       reader(std::uint32_t index)
    {
        context.flush();
        const std::uint8_t *const bytes = kmt().command_bytes(index);
        CHECK(bytes != nullptr);
        if (bytes == nullptr) return av::WireReader(nullptr, 0u);
        return av::WireReader(bytes + av::CommandHeader::encoded_size,
                              av::MockKmt::journal_bytes - av::CommandHeader::encoded_size);
    }
    void read_at(std::uint32_t index, std::uint64_t offset, std::uint64_t size, std::uint32_t name = buffer)
    {
        CHECK_EQ(id(index), ids::kCmd_glGetNamedBufferSubData);
        av::WireReader reader_ = reader(index);
        std::uint64_t  value = 0u;
        CHECK(reader_.read_varint(value));
        CHECK_EQ(value, name);
        CHECK(reader_.read_varint(value));
        CHECK_EQ(value, offset);
        CHECK(reader_.read_varint(value));
        CHECK_EQ(value, size);
    }
    Write write_at(std::uint32_t index)
    {
        CHECK_EQ(id(index), ids::kCmd_glNamedBufferSubData);
        av::WireReader reader_ = reader(index);
        Write          sent;
        std::uint64_t  want = 0u;
        CHECK(reader_.read_varint(sent.buffer));
        CHECK(reader_.read_varint(sent.offset));
        CHECK(reader_.read_varint(sent.size));
        CHECK(reader_.read_pod(sent.mode));
        CHECK(reader_.read_varint(want));
        CHECK_EQ(want, sent.size);
        if (sent.mode == blob_mode) CHECK(reader_.read_varint(sent.lease));
        if (sent.mode == inline_mode) CHECK(reader_.read(&sent.first, 1u));
        return sent;
    }
    std::uint8_t *bytes() { return mapping->at(); }
    void          sent_exactly(std::uint32_t from, std::uint64_t offset, std::uint64_t size)
    {
        CHECK_EQ(commands() - from, 1u);
        const Write sent = write_at(from);
        CHECK_EQ(sent.offset, offset);
        CHECK_EQ(sent.size, size);
    }
};

void pattern(std::uint8_t *bytes, std::size_t size, std::uint8_t seed)
{
    for (std::size_t at = 0u; at < size; at++) bytes[at] = static_cast<std::uint8_t>(at * 7u + seed);
}

}

TEST(buffer_mapping, a_read_map_is_the_hosts_bytes_read_in_chunks_a_reply_holds)
{ Rig rig;
  CHECK(rig.mappings.invariants_hold());
  const std::uint64_t length = rig.read_bytes() + 8u;
  std::uint8_t        first[16];
  std::uint8_t        second[8];
  pattern(first, sizeof first, 1u);
  pattern(second, sizeof second, 90u);
  rig.host().gl_bytes(first, sizeof first);
  rig.host().gl_bytes(second, sizeof second);
  const std::uint32_t before = rig.commands();
  CHECK_STATUS(rig.map(buffer, 32u, length, read_only), Status::ok);
  CHECK(rig.mapping->invariants_hold());
  CHECK_EQ(rig.commands() - before, 2u);
  CHECK_EQ(rig.shadows.held(), 0u);
  rig.read_at(before, 32u, rig.read_bytes());
  rig.read_at(before + 1u, 32u + rig.read_bytes(), 8u);
  CHECK(std::memcmp(rig.bytes(), first, sizeof first) == 0);
  CHECK_EQ(rig.bytes()[sizeof first], 0u);
  CHECK_EQ(rig.bytes()[rig.read_bytes() - 1u], 0u);
  CHECK(std::memcmp(rig.bytes() + rig.read_bytes(), second, sizeof second) == 0);
  CHECK_EQ(rig.mapping->buffer(), buffer);
  CHECK_EQ(rig.mapping->offset(), 32u);
  CHECK_EQ(rig.mapping->bytes(), length);
  CHECK_EQ(rig.mapping->access(), read_only);
  CHECK(!rig.mapping->persistent_writes());
  rig.bytes()[0] = 0xEEu;
  rig.write_back();
  CHECK_EQ(rig.commands() - before, 2u);
  CHECK_STATUS(rig.mapping->flushable(0u, 1u), Status::invalid_state);
  CHECK(rig.mapping->seen() == nullptr);
  CHECK_EQ(rig.mappings.count(), 1u);
  CHECK(rig.mapping->invariants_hold()); }

TEST(buffer_mapping, a_read_write_map_sends_back_only_the_bytes_changed_since_the_last_write_back)
{ Rig rig;
  std::uint8_t data[24];
  pattern(data, sizeof data, 3u);
  rig.host().gl_bytes(data, sizeof data);
  CHECK_STATUS(rig.map(buffer, 4u, sizeof data, read_write), Status::ok);
  CHECK_EQ(rig.shadows.held(), 1u);
  CHECK(rig.mapping->seen() != nullptr);
  const std::uint32_t before = rig.commands();
  rig.write_back();
  CHECK_EQ(rig.commands(), before);
  rig.bytes()[17] = 0xABu;
  rig.write_back();
  rig.write_back();
  CHECK_EQ(rig.commands() - before, 1u);
  const Write sent = rig.write_at(before);
  CHECK_EQ(sent.buffer, buffer);
  CHECK_EQ(sent.offset, 4u + 17u);
  CHECK_EQ(sent.size, 1u);
  CHECK_EQ(sent.mode, inline_mode);
  CHECK_EQ(sent.first, 0xABu);
  CHECK_EQ(rig.shadows.covering(buffer, 4u + 17u, 1u)[0], 0xABu);
  CHECK(!rig.mapping->persistent_writes());
  CHECK(rig.mapping->invariants_hold()); }

TEST(buffer_mapping, a_write_only_map_starts_from_the_hosts_bytes_then_from_the_guests_copy)
{ Rig          rig;
  std::uint8_t data[64];
  pattern(data, sizeof data, 11u);
  rig.host().gl_bytes(data, sizeof data);
  std::uint32_t before = rig.commands();
  CHECK_STATUS(rig.map(buffer, 8u, sizeof data, write_only), Status::ok);
  CHECK_EQ(rig.commands() - before, 1u);
  rig.read_at(before, 8u, sizeof data);
  CHECK(std::memcmp(rig.bytes(), data, sizeof data) == 0);
  CHECK_EQ(rig.shadows.held(), 1u);
  rig.bytes()[40] = 0xEEu;
  before = rig.commands();
  rig.write_back();
  CHECK_EQ(rig.commands() - before, 1u);
  CHECK_EQ(rig.write_at(before).offset, 8u + 40u);
  CHECK_EQ(rig.write_at(before).size, 1u);
  rig.close();
  before = rig.commands();
  CHECK_STATUS(rig.map(buffer, 16u, 40u, write_only), Status::ok);
  CHECK_EQ(rig.commands(), before);
  const std::uint8_t *const seen = rig.bytes();
  CHECK(std::memcmp(seen, data + 8u, 32u) == 0);
  CHECK_EQ(seen[32], 0xEEu);
  CHECK(std::memcmp(seen + 33u, data + 41u, 7u) == 0);
  rig.write_back();
  CHECK_EQ(rig.commands(), before);
  CHECK(rig.mapping->invariants_hold()); }

TEST(buffer_mapping, a_map_with_nothing_to_keep_asks_the_host_nothing)
{ constexpr std::uint32_t accesses[] = {invalidating, BufferMapping::map_write | BufferMapping::map_invalidate_buffer,
                                          explicit_write, persistent | explicit_write, write_only};
  for (const std::uint32_t access : accesses) {
    Rig rig;
    if (access == write_only) rig.shadows.respecify(buffer, 64, false);
    const std::uint32_t before = rig.commands();
    CHECK_STATUS(rig.map(buffer, 0u, 64u, access), Status::ok);
    CHECK_EQ(rig.commands(), before);
    for (std::uint32_t at = 0u; at < 64u; at++) CHECK_EQ(rig.bytes()[at], 0u);
    CHECK_EQ(rig.shadows.held(), 0u);
    CHECK(rig.mapping->seen() == nullptr);
    CHECK(rig.mapping->invariants_hold());
  } }

TEST(buffer_mapping, a_whole_write_back_becomes_the_copy)
{ Rig rig;
  rig.shadows.respecify(buffer, 64, false);
  CHECK_STATUS(rig.map(buffer, 0u, 16u, write_only), Status::ok);
  pattern(rig.bytes(), 16u, 2u);
  const std::uint32_t before = rig.commands();
  rig.write_back();
  CHECK_EQ(rig.commands() - before, 1u);
  CHECK_EQ(rig.write_at(before).size, 16u);
  CHECK(!rig.shadows.fresh(buffer));
  CHECK(std::memcmp(rig.shadows.covering(buffer, 0u, 16u), rig.bytes(), 16u) == 0);
  CHECK(rig.mapping->seen() == nullptr); }

TEST(buffer_mapping, changes_closer_than_the_merge_gap_go_as_one_write_while_the_host_wrote_nothing)
{ constexpr std::uint64_t length = 1029u;
  struct Span {
      std::uint64_t offset;
      std::uint64_t size;
  };
  constexpr struct {
      std::uint64_t changes[3];
      std::uint32_t count;
      Span          writes[2];
      std::uint32_t written;
  } cases[] = {
      {{0u, 200u, 1027u}, 3u, {{0u, 201u}, {1027u, 1u}}, 2u},
      {{1016u, 1028u, 0u}, 2u, {{1016u, 13u}, {0u, 0u}}, 1u},
      {{1016u, 0u, 0u}, 1u, {{1016u, 1u}, {0u, 0u}}, 1u},
      {{0u, 256u, 0u}, 2u, {{0u, 257u}, {0u, 0u}}, 1u},
      {{0u, 257u, 0u}, 2u, {{0u, 1u}, {257u, 1u}}, 2u},
  };
  static_assert(BufferMapTransfer::merge_gap == 256u, "the cases are drawn for this gap");
  for (const auto &row : cases) {
    Rig          rig;
    std::uint8_t zeros[length] = {};
    rig.shadows.keep(buffer, 0u, length, zeros);
    CHECK_STATUS(rig.map(buffer, 0u, length, write_only), Status::ok);
    for (std::uint32_t change = 0u; change < row.count; change++) rig.bytes()[row.changes[change]] = 0x77u;
    const std::uint32_t before = rig.commands();
    rig.write_back();
    CHECK_EQ(rig.commands() - before, row.written);
    for (std::uint32_t write = 0u; write < row.written; write++) {
      const Write sent = rig.write_at(before + write);
      CHECK_EQ(sent.offset, row.writes[write].offset);
      CHECK_EQ(sent.size, row.writes[write].size);
    }
    rig.write_back();
    CHECK_EQ(rig.commands() - before, row.written);
    CHECK(rig.mapping->invariants_hold());
  } }

TEST(buffer_mapping, once_the_host_may_have_written_only_the_changed_bytes_go_and_each_to_the_byte)
{ constexpr std::uint64_t length = 1029u;
  struct Span {
      std::uint64_t offset;
      std::uint64_t size;
  };
  constexpr struct {
      Span          changes[2];
      std::uint32_t count;
      std::uint8_t  value;
      bool          distrusted;
  } cases[] = {
      {{{5u, 25u}, {0u, 0u}}, 1u, 0x77u, false},
      {{{1021u, 8u}, {0u, 0u}}, 1u, 0x77u, false},
      {{{0u, 1029u}, {0u, 0u}}, 1u, 0x80u, false},
      {{{8u, 4u}, {13u, 3u}}, 2u, 0x01u, false},
      {{{3u, 1u}, {11u, 1u}}, 2u, 0x77u, false},
      {{{0u, 1u}, {200u, 1u}}, 2u, 0xFFu, true},
      {{{16u, 7u}, {24u, 9u}}, 2u, 0x01u, true},
  };
  for (const auto &row : cases) {
    Rig          rig;
    std::uint8_t zeros[length] = {};
    rig.shadows.keep(buffer, 0u, length, zeros);
    CHECK_STATUS(rig.map(buffer, 0u, length, coherent_write), Status::ok);
    if (row.distrusted)
      rig.shadows.distrust();
    else
      rig.mapping->host_wrote();
    for (std::uint32_t change = 0u; change < row.count; change++)
      std::memset(rig.bytes() + row.changes[change].offset, row.value, row.changes[change].size);
    const std::uint32_t before = rig.commands();
    rig.write_back();
    CHECK_EQ(rig.commands() - before, row.count);
    for (std::uint32_t change = 0u; change < row.count; change++) {
      const Write sent = rig.write_at(before + change);
      CHECK_EQ(sent.offset, row.changes[change].offset);
      CHECK_EQ(sent.size, row.changes[change].size);
    }
    rig.write_back();
    CHECK_EQ(rig.commands() - before, row.count);
    CHECK(rig.mapping->invariants_hold());
  } }

TEST(buffer_mapping, changes_further_apart_than_the_gap_each_go_alone)
{ constexpr std::uint32_t changes = 33u;
  constexpr std::uint64_t stride = 512u;
  constexpr std::uint64_t length = stride * changes;
  static std::uint8_t     zeros[length];
  Rig rig;
  rig.shadows.keep(buffer, 0u, length, zeros);
  CHECK_STATUS(rig.map(buffer, 0u, length, write_only), Status::ok);
  for (std::uint32_t change = 0u; change < changes; change++) rig.bytes()[change * stride] = 0x77u;
  const std::uint32_t before = rig.commands();
  rig.write_back();
  CHECK_EQ(rig.commands() - before, changes);
  for (std::uint32_t change = 0u; change < changes; change++) {
    const Write sent = rig.write_at(before + change);
    CHECK_EQ(sent.offset, change * stride);
    CHECK_EQ(sent.size, 1u);
  }
  rig.write_back();
  CHECK_EQ(rig.commands() - before, changes); }

TEST(buffer_mapping, an_explicit_map_sends_each_flushed_range_when_flushed_and_nothing_between_them)
{ Rig          rig;
  std::uint8_t zeros[64] = {};
  rig.shadows.keep(buffer, 100u, sizeof zeros, zeros);
  CHECK_STATUS(rig.map(buffer, 100u, 64u, explicit_write), Status::ok);
  CHECK(rig.mapping->seen() == nullptr);
  CHECK_STATUS(rig.mapping->flushable(0u, 0u), Status::ok);
  CHECK_STATUS(rig.mapping->flushable(64u, 0u), Status::ok);
  CHECK_STATUS(rig.mapping->flushable(65u, 0u), Status::invalid_parameter);
  CHECK_STATUS(rig.mapping->flushable(60u, 5u), Status::invalid_parameter);
  CHECK_STATUS(rig.mapping->flushable(1u, ~std::uint64_t{0}), Status::invalid_parameter);
  rig.bytes()[10] = 0x5Au;
  rig.bytes()[11] = 0x5Bu;
  rig.bytes()[16] = 0x77u;
  std::memset(rig.bytes() + 20, 0x6C, 4u);
  std::uint32_t before = rig.commands();
  rig.flush(10u, 2u);
  CHECK_EQ(rig.commands() - before, 1u);
  Write sent = rig.write_at(before);
  CHECK_EQ(sent.offset, 110u);
  CHECK_EQ(sent.size, 2u);
  CHECK_EQ(sent.first, 0x5Au);
  before = rig.commands();
  rig.flush(20u, 4u);
  rig.flush(30u, 0u);
  rig.write_back();
  CHECK_EQ(rig.commands() - before, 1u);
  sent = rig.write_at(before);
  CHECK_EQ(sent.offset, 120u);
  CHECK_EQ(sent.size, 4u);
  CHECK_EQ(sent.first, 0x6Cu);
  const std::uint8_t *const copy = rig.shadows.covering(buffer, 100u, 64u);
  CHECK_EQ(copy[10], 0x5Au);
  CHECK_EQ(copy[16], 0u);
  CHECK_EQ(copy[23], 0x6Cu);
  CHECK(rig.mapping->invariants_hold()); }

TEST(buffer_mapping, a_coherent_explicit_map_sends_what_changed_as_well_as_what_was_flushed)
{ Rig rig;
  rig.host().gl_bytes(nullptr, 0u);
  CHECK_STATUS(rig.map(buffer, 0u, 32u, coherent_write | BufferMapping::map_flush_explicit), Status::ok);
  CHECK(rig.mapping->seen() != nullptr);
  rig.bytes()[3] = 1u;
  std::uint32_t before = rig.commands();
  rig.write_back();
  rig.sent_exactly(before, 3u, 1u);
  rig.bytes()[8] = 2u;
  rig.bytes()[9] = 2u;
  before = rig.commands();
  rig.flush(8u, 2u);
  rig.write_back();
  rig.sent_exactly(before, 8u, 2u);
  CHECK(rig.mapping->invariants_hold()); }

TEST(buffer_mapping, a_persistent_map_is_a_persistent_writer_only_when_it_writes)
{ constexpr struct {
      std::uint32_t access;
      bool          writes;
  } cases[] = {
      {BufferMapping::map_persistent | BufferMapping::map_write, true},
      {BufferMapping::map_persistent | read_write, true},
      {BufferMapping::map_persistent | write_only | BufferMapping::map_flush_explicit, true},
      {BufferMapping::map_persistent | read_only, false},
      {write_only, false},
  };
  for (const auto &row : cases) {
    Rig rig;
    if ((row.access & BufferMapping::map_flush_explicit) == 0u) rig.host().gl_bytes(nullptr, 0u);
    CHECK_STATUS(rig.map(buffer, 0u, 4u, row.access), Status::ok);
    CHECK_EQ(rig.mapping->persistent_writes(), row.writes);
  } }

TEST(buffer_mapping, only_a_coherent_persistent_write_map_has_writes_other_readers_see_before_a_barrier)
{ constexpr struct {
      std::uint32_t access;
      bool          seen;
  } cases[] = {
      {BufferMapping::map_persistent | BufferMapping::map_write | BufferMapping::map_coherent, true},
      {BufferMapping::map_persistent | explicit_write | BufferMapping::map_coherent, true},
      {BufferMapping::map_persistent | read_write | BufferMapping::map_coherent, true},
      {BufferMapping::map_persistent | explicit_write, false},
      {BufferMapping::map_persistent | BufferMapping::map_write, false},
      {BufferMapping::map_persistent | read_only | BufferMapping::map_coherent, false},
      {write_only | BufferMapping::map_coherent, false},
      {explicit_write, false},
  };
  for (const auto &row : cases) {
    const BufferMapping mapping(buffer, 0u, 16u, row.access);
    CHECK_EQ(mapping.writes_readers_see(), row.seen);
    CHECK(!row.seen || mapping.persistent_writes());
  } }

TEST(buffer_mapping, a_map_compares_against_what_the_client_saw_unless_the_client_names_every_range_it_wrote)
{ constexpr struct {
      std::uint32_t access;
      bool          diffs;
  } cases[] = {
      {write_only, true},
      {read_write, true},
      {invalidating, true},
      {read_only, false},
      {explicit_write, false},
      {persistent | explicit_write, false},
      {persistent | coherent | explicit_write, true},
      {persistent | read_only | coherent, false},
  };
  for (const auto &row : cases) CHECK_EQ(BufferMapping(buffer, 0u, 16u, row.access).diffs(), row.diffs); }

TEST(buffer_mapping, a_range_larger_than_the_arena_crosses_in_leases_and_waits_for_room_between)
{ Rig rig;
  const std::uint64_t mib = std::uint64_t{1} << 20u;
  const std::uint64_t length = 33u * mib;
  std::vector<std::uint8_t> block(static_cast<std::size_t>(32u * mib));
  rig.wire().blobs().lend(block.data(), block.size());
  for (std::uint32_t refusals = 0u; refusals < 8u; refusals++) rig.host().blob_import(av::BlobImportAnswer::no_room, 0u);
  CHECK_EQ(rig.wire().blobs().room(), 32u * mib);
  CHECK_STATUS(rig.map(buffer, 0u, length, invalidating), Status::ok);
  pattern(rig.bytes(), static_cast<std::size_t>(length), 2u);
  const std::uint32_t before = rig.commands();
  rig.write_back();
  CHECK_EQ(rig.commands() - before, 2u);
  for (std::uint32_t chunk = 0u; chunk < 1u; chunk++) {
    const Write sent = rig.write_at(before + chunk);
    CHECK_EQ(sent.mode, blob_mode);
    CHECK_EQ(sent.offset, chunk * av::TransferRoom::lent_bytes);
    CHECK_EQ(sent.size, av::TransferRoom::lent_bytes);
    CHECK_EQ(sent.lease, chunk * av::TransferRoom::lent_bytes);
  }
  const Write last = rig.write_at(before + 1u);
  CHECK_EQ(last.mode, blob_mode);
  CHECK_EQ(last.offset, 32u * mib);
  CHECK_EQ(last.size, mib);
  CHECK_EQ(last.lease, 0u);
  av::ClientBlobArena  &blobs = rig.wire().blobs();
  const av::ClientBlobLease top = blobs.take(1u);
  CHECK_EQ(top.offset(), mib);
  const auto *const base = static_cast<const std::uint8_t *>(top.data()) - top.offset();
  CHECK(std::memcmp(base, rig.bytes() + 32u * mib, static_cast<std::size_t>(mib)) == 0);
  blobs.give_back(top); }

TEST(buffer_mapping, without_room_in_the_arena_or_without_an_arena_the_bytes_go_inline)
{ Rig rig;
  const std::size_t length = rig.inline_write_bytes() + 8u;
  CHECK_STATUS(rig.map(buffer, 0u, length, invalidating), Status::ok);
  pattern(rig.bytes(), length, 9u);
  std::uint8_t small[64];
  rig.wire().blobs().lend(small, sizeof small);
  rig.host().blob_import(av::BlobImportAnswer::no_room, 0u);
  rig.host().blob_import(av::BlobImportAnswer::no_room, 0u);
  std::uint32_t before = rig.commands();
  rig.write_back();
  std::uint32_t after = rig.commands();
  std::uint32_t writes[2] = {};
  std::uint32_t found = 0u;
  for (std::uint32_t index = before; index < after; index++) {
      if (rig.kmt().command_id(index) == ids::kCmd_glNamedBufferSubData && found < 2u) writes[found++] = index;
      else CHECK_EQ(rig.kmt().command_id(index), av::CommandHeader::import_blob_id);
  }
  CHECK_EQ(found, 2u);
  Write sent = rig.write_at(writes[0]);
  CHECK_EQ(sent.mode, inline_mode);
  CHECK_EQ(sent.size, rig.inline_write_bytes());
  CHECK_EQ(sent.first, 9u);
  sent = rig.write_at(writes[1]);
  CHECK_EQ(sent.mode, inline_mode);
  CHECK_EQ(sent.offset, rig.inline_write_bytes());
  CHECK_EQ(sent.size, 8u);
  CHECK_EQ(sent.first, rig.bytes()[rig.inline_write_bytes()]);
  rig.wire().blobs().lend(nullptr, 0u);
  pattern(rig.bytes(), length, 10u);
  before = rig.commands();
  rig.write_back();
  CHECK_EQ(rig.commands() - before, 2u);
  CHECK_EQ(rig.write_at(before).size, rig.inline_write_bytes());
  CHECK_EQ(rig.write_at(before + 1u).size, 8u); }

TEST(buffer_mapping, refuses_no_buffer_no_bytes_and_no_memory_and_holds_nothing_then)
{ Rig rig;
  const std::uint32_t before = rig.commands();
  CHECK_STATUS(rig.map(0u, 0u, 4u, read_only), Status::invalid_parameter);
  CHECK_STATUS(rig.map(buffer, 0u, 0u, read_only), Status::invalid_parameter);
  rig.context_rig.platform().fail_allocation_at(1u);
  CHECK_STATUS(rig.map(buffer, 0u, 4u, read_only), Status::no_memory);
  CHECK_EQ(rig.commands(), before);
  CHECK(rig.mapping == nullptr);
  CHECK_EQ(rig.mappings.count(), 0u);
  CHECK(rig.mappings.invariants_hold()); }

TEST(buffer_mapping, without_memory_for_what_the_client_saw_a_map_is_refused_before_it_asks_the_host)
{ Rig          rig;
  std::uint8_t zeros[16] = {};
  rig.shadows.keep(buffer, 0u, sizeof zeros, zeros);
  const std::uint32_t before = rig.commands();
  std::uint32_t       failed = 0u;
  for (std::uint32_t nth = 1u; nth < 16u; nth++) {
    rig.context_rig.platform().fail_allocation_at(nth);
    const Status made = rig.map(buffer, 0u, sizeof zeros, coherent_write);
    if (made == Status::ok) break;
    CHECK_STATUS(made, Status::no_memory);
    CHECK(rig.mapping == nullptr);
    CHECK_EQ(rig.mappings.count(), 0u);
    failed++;
  }
  rig.context_rig.platform().fail_allocation_at(0u);
  CHECK(failed >= 2u);
  CHECK(rig.mapping != nullptr);
  CHECK(rig.mapping->seen() != nullptr);
  CHECK_EQ(rig.commands(), before);
  CHECK(rig.mappings.invariants_hold()); }

TEST(buffer_mapping, reports_its_range_access_and_what_it_knows_of_the_hosts_bytes)
{ Rig          rig;
  std::uint8_t zeros[32] = {};
  rig.shadows.keep(buffer, 12u, sizeof zeros, zeros);
  CHECK_STATUS(rig.map(buffer, 12u, 32u, coherent_write), Status::ok);
  char            bytes[256];
  av::StateWriter writer(bytes, sizeof bytes);
  rig.mapping->report(writer, 5u);
  CHECK(std::strcmp(writer.dump(),
                    "mapping/5 buffer=7 offset=12 length=32 access=0x00000000000000C2 seen=true stale=false") == 0);
  rig.mapping->host_wrote();
  av::StateWriter later(bytes, sizeof bytes);
  rig.mapping->report(later, 5u);
  CHECK(std::strcmp(later.dump(),
                    "mapping/5 buffer=7 offset=12 length=32 access=0x00000000000000C2 seen=true stale=true") == 0); }

TEST(buffer_mapping_invariants, fail_for_a_half_held_range_or_seen_bytes_a_map_cannot_use)
{ std::uint8_t stray = 0u;
  std::uint8_t copy[8] = {};
  std::uint8_t seen[8] = {};
  BufferMapping unnamed;
  CHECK(unnamed.invariants_hold());
  unnamed.hand(&stray, av::icd::StagedMapping::Memory::named);
  CHECK(!unnamed.invariants_hold());
  BufferMapping empty(buffer, 0u, 0u, explicit_write);
  CHECK(empty.invariants_hold());
  empty.hand(&stray, av::icd::StagedMapping::Memory::copy);
  CHECK(!empty.invariants_hold());
  BufferMapping unheld(buffer, 0u, 8u, write_only);
  unheld.hold_seen(seen);
  CHECK(!unheld.invariants_hold());
  constexpr struct {
      std::uint32_t access;
      bool          holds;
  } cases[] = {
      {write_only, true},
      {read_write, true},
      {kept_read_write, true},
      {coherent_write | BufferMapping::map_flush_explicit, true},
      {read_only, false},
      {persistent | read_only, false},
      {explicit_write, false},
      {read_write | BufferMapping::map_flush_explicit, false},
  };
  for (const auto &row : cases) {
    BufferMapping mapping(buffer, 0u, 8u, row.access);
    mapping.hand(copy, av::icd::StagedMapping::Memory::copy);
    CHECK(mapping.invariants_hold());
    mapping.hold_seen(seen);
    CHECK_EQ(mapping.invariants_hold(), row.holds);
    mapping.hold_seen(copy);
    CHECK(!mapping.invariants_hold());
  } }

TEST(buffer_mapping, a_refresh_reads_the_range_again_only_once_the_host_may_have_written_it)
{ Rig          rig;
  std::uint8_t data[64];
  std::uint8_t host[64];
  pattern(data, sizeof data, 1u);
  pattern(host, sizeof host, 101u);
  rig.host().gl_bytes(data, sizeof data);
  CHECK_STATUS(rig.map(buffer, 8u, sizeof data, coherent_write), Status::ok);
  std::uint32_t before = rig.commands();
  rig.refresh();
  CHECK_EQ(rig.commands(), before);
  rig.mapping->host_wrote();
  rig.host().gl_bytes(host, sizeof host);
  rig.refresh();
  CHECK_EQ(rig.commands() - before, 1u);
  rig.read_at(before, 8u, sizeof host);
  CHECK(std::memcmp(rig.bytes(), host, sizeof host) == 0);
  CHECK(!rig.mapping->stale());
  before = rig.commands();
  rig.refresh();
  CHECK_EQ(rig.commands(), before);
  rig.bytes()[16] = data[16];
  rig.write_back();
  rig.sent_exactly(before, 8u + 16u, 1u);
  rig.shadows.distrust();
  before = rig.commands();
  rig.host().gl_bytes(host, sizeof host);
  rig.refresh();
  CHECK_EQ(rig.commands() - before, 1u);
  rig.read_at(before, 8u, sizeof host);
  CHECK(rig.mapping->invariants_hold()); }

TEST(buffer_mapping, a_refresh_writes_back_first_and_keeps_every_byte_the_client_changed_and_has_not_sent)
{ Rig          rig;
  std::uint8_t data[64];
  std::uint8_t host[64];
  pattern(data, sizeof data, 1u);
  pattern(host, sizeof host, 101u);
  rig.host().gl_bytes(data, sizeof data);
  CHECK_STATUS(rig.map(buffer, 0u, sizeof data, kept_read_write), Status::ok);
  CHECK(rig.mapping->seen() != nullptr);
  rig.bytes()[5] = 0xEEu;
  std::uint32_t before = rig.commands();
  rig.host().gl_bytes(host, sizeof host);
  rig.refresh();
  CHECK_EQ(rig.commands() - before, 1u);
  rig.read_at(before, 0u, sizeof host);
  CHECK_EQ(rig.bytes()[5], 0xEEu);
  CHECK(std::memcmp(rig.bytes(), host, 5u) == 0);
  CHECK(std::memcmp(rig.bytes() + 6, host + 6, sizeof host - 6u) == 0);
  before = rig.commands();
  rig.flush(5u, 1u);
  CHECK_EQ(rig.write_at(before).first, 0xEEu);
  rig.sent_exactly(before, 5u, 1u);
  before = rig.commands();
  rig.host().gl_bytes(data, sizeof data);
  rig.refresh();
  CHECK(std::memcmp(rig.bytes(), data, sizeof data) == 0);
  Rig seen;
  seen.host().gl_bytes(data, sizeof data);
  CHECK_STATUS(seen.map(buffer, 0u, sizeof data, persistent | coherent | read_write), Status::ok);
  seen.bytes()[9] = 0xEDu;
  before = seen.commands();
  seen.host().gl_bytes(host, sizeof host);
  seen.refresh();
  CHECK_EQ(seen.commands() - before, 2u);
  CHECK_EQ(seen.write_at(before).offset, 9u);
  seen.read_at(before + 1u, 0u, sizeof host);
  CHECK(std::memcmp(seen.bytes(), host, sizeof host) == 0);
  CHECK(seen.mapping->invariants_hold()); }

TEST(buffer_mapping, a_refresh_larger_than_one_reply_is_read_and_kept_piece_by_piece)
{ Rig rig;
  const std::uint32_t room = static_cast<std::uint32_t>(rig.read_bytes());
  const std::size_t length = room + 8u;
  constexpr std::uint32_t scripted = 16u;
  std::vector<std::uint8_t> data(length);
  std::vector<std::uint8_t> host(length);
  pattern(data.data(), length, 1u);
  pattern(host.data(), length, 77u);
  rig.host().gl_bytes(data.data(), scripted);
  rig.host().gl_bytes(data.data() + room, 8u);
  CHECK_STATUS(rig.map(buffer, 0u, length, kept_read_write), Status::ok);
  CHECK(std::memcmp(rig.bytes(), data.data(), scripted) == 0);
  CHECK(std::memcmp(rig.bytes() + room, data.data() + room, 8u) == 0);
  rig.bytes()[1] = static_cast<std::uint8_t>(host[1] + 1u);
  rig.bytes()[room + 2u] = static_cast<std::uint8_t>(host[room + 2u] + 1u);
  const std::uint8_t first = rig.bytes()[1], last = rig.bytes()[room + 2u];
  const std::uint32_t before = rig.commands();
  rig.host().gl_bytes(host.data(), scripted);
  rig.host().gl_bytes(host.data() + room, 8u);
  rig.refresh();
  CHECK_EQ(rig.commands() - before, 2u);
  rig.read_at(before, 0u, room);
  rig.read_at(before + 1u, room, 8u);
  CHECK_EQ(rig.bytes()[0], host[0]);
  CHECK_EQ(rig.bytes()[1], first);
  CHECK_EQ(rig.bytes()[scripted - 1u], host[scripted - 1u]);
  CHECK_EQ(rig.bytes()[room + 1u], host[room + 1u]);
  CHECK_EQ(rig.bytes()[room + 2u], last);
  CHECK_EQ(rig.bytes()[length - 1u], host[length - 1u]); }

TEST(buffer_mapping, a_persistent_read_map_is_read_again_at_every_refresh)
{ Rig          rig;
  std::uint8_t host[16];
  pattern(host, sizeof host, 5u);
  rig.host().gl_bytes(nullptr, 0u);
  CHECK_STATUS(rig.map(buffer, 0u, sizeof host, persistent | read_only), Status::ok);
  CHECK(rig.mapping->seen() == nullptr);
  const std::uint32_t before = rig.commands();
  rig.host().gl_bytes(host, sizeof host);
  rig.refresh();
  CHECK_EQ(rig.commands() - before, 1u);
  CHECK(std::memcmp(rig.bytes(), host, sizeof host) == 0); }

TEST(buffer_mapping, a_write_the_icd_sends_into_the_range_is_what_the_client_saw_there)
{ Rig          rig;
  std::uint8_t zeros[8] = {};
  rig.shadows.keep(buffer, 4u, sizeof zeros, zeros);
  CHECK_STATUS(rig.map(buffer, 4u, 8u, coherent_write), Status::ok);
  const std::uint8_t sent[8] = {0xA0u, 0xA1u, 0xA2u, 0xA3u, 0xA4u, 0xA5u, 0xA6u, 0xA7u};
  rig.transfer.wrote(*rig.mapping, 0u, 6u, sent);
  rig.transfer.wrote(*rig.mapping, 10u, 8u, sent + 2);
  rig.transfer.wrote(*rig.mapping, 12u, 4u, sent);
  rig.transfer.wrote(*rig.mapping, 0u, 4u, sent);
  const std::uint8_t expected[8] = {0xA4u, 0xA5u, 0u, 0u, 0u, 0u, 0xA2u, 0xA3u};
  CHECK(std::memcmp(rig.bytes(), expected, sizeof expected) == 0);
  CHECK(std::memcmp(rig.mapping->seen(), expected, sizeof expected) == 0);
  const std::uint32_t before = rig.commands();
  rig.write_back();
  CHECK_EQ(rig.commands(), before);
  Rig blank;
  CHECK_STATUS(blank.map(buffer, 4u, 8u, invalidating), Status::ok);
  blank.transfer.wrote(*blank.mapping, 6u, 2u, sent);
  CHECK_EQ(blank.bytes()[2], 0xA0u);
  CHECK(blank.mapping->seen() == nullptr); }

namespace {

constexpr GLenum array_buffer = 0x8892u, static_draw = 0x88E4u;

GLuint made_buffer(av::GlTransferHost &host, const std::uint8_t *bytes, std::size_t size)
{
    GLuint name = 0u;
    ids::av_glGenBuffers(host, 1, &name);
    ids::av_glBindBuffer(host, array_buffer, name);
    ids::av_glBufferData(host, array_buffer, static_cast<GLsizeiptr>(size), bytes, static_draw);
    return name;
}

}

TEST(buffer_mapping, the_client_and_the_host_writing_apart_in_one_persistent_map_both_keep_what_they_wrote)
{ constexpr std::size_t   size = 4096u;
  av::GlTransferHost      host;
  av::MockPlatform        platform;
  BufferShadows           shadows{platform};
  av::icd::OpenMappings<BufferMapping> mappings{platform};
  BufferMapTransfer       transfer{platform, shadows};
  std::vector<std::uint8_t> before(size), copied(size);
  pattern(before.data(), size, 3u);
  pattern(copied.data(), size, 200u);
  const GLuint mapped = made_buffer(host, before.data(), size);
  const GLuint source = made_buffer(host, copied.data(), size);
  BufferMapping *mapping = nullptr;
  CHECK_STATUS(mappings.stage(BufferMapping(mapped, 0u, size, coherent_write), mapping), Status::ok);
  CHECK_STATUS(transfer.start(host, *mapping), Status::ok);
  CHECK(std::memcmp(mapping->at(), before.data(), size) == 0);
  std::memset(mapping->at(), 0x11, 256u);
  transfer.write_back(host, *mapping);
  shadows.forget(mapped);
  mapping->host_wrote();
  ids::av_glCopyNamedBufferSubData(host, source, mapped, 1024, 1024, 512);
  std::memset(mapping->at() + 2048, 0x22, 256u);
  transfer.write_back(host, *mapping);
  const std::uint8_t *const held = host.buffer(mapped);
  for (std::size_t at = 0u; at < size; at++) {
    const std::uint8_t want = at < 256u                    ? 0x11u
                              : at >= 1024u && at < 1536u  ? copied[at]
                              : at >= 2048u && at < 2304u  ? 0x22u
                                                           : before[at];
    if (held[at] != want) {
      CHECK_EQ(at, size);
      break;
    }
  }
  transfer.refresh(host, *mapping);
  CHECK(std::memcmp(mapping->at() + 1024, copied.data() + 1024, 512u) == 0);
  mapping->at()[1024] = before[1024];
  transfer.write_back(host, *mapping);
  CHECK_EQ(host.buffer(mapped)[1024], before[1024]);
  CHECK_EQ(host.buffer(mapped)[1025], copied[1025]);
  CHECK(mapping->invariants_hold());
  transfer.close(*mapping);
  mappings.close(*mapping); }
