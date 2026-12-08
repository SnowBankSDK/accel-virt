#include "core/support/status.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/resources/host_memory_request.hpp"
#include "proto/virtio_gpu/blob_request.hpp"
#include "proto/virtio_gpu/create_blob_request.hpp"
#include "proto/wire/wire_reader.hpp"

#include <cstdint>
#include <cstring>

using av::BlobRequest;
using av::CreateBlobRequest;
using av::HostMemoryRequest;
using av::Status;
using av::WireReader;

namespace {

void put32(std::uint8_t *bytes, std::size_t offset, std::uint32_t value) { std::memcpy(bytes + offset, &value, 4); }
void put64(std::uint8_t *bytes, std::size_t offset, std::uint64_t value) { std::memcpy(bytes + offset, &value, 8); }

}

TEST(create_blob_request_decode, reads_the_fixed_part_after_the_header)
{ std::uint8_t bytes[CreateBlobRequest::fixed_size + CreateBlobRequest::entry_size] = {};
  put32(bytes, 0u, 0x010Cu);
  put32(bytes, 24u, 7u);
  put32(bytes, 28u, 2u);
  put32(bytes, 32u, 1u);
  put32(bytes, 36u, 3u);
  put64(bytes, 40u, 0x1122334455667788ull);
  put64(bytes, 48u, 0x10000u);
  WireReader reader(bytes, sizeof bytes);
  CreateBlobRequest request;
  CHECK_STATUS(request.decode(reader), Status::ok);
  CHECK_EQ(request.resource_id(), 7u);
  CHECK_EQ(request.memory(), 2u);
  CHECK_EQ(request.flags(), 1u);
  CHECK_EQ(request.entries(), 3u);
  CHECK_EQ(request.blob_id(), 0x1122334455667788ull);
  CHECK_EQ(request.size(), 0x10000u);
  CHECK_EQ(request.named(), 0u);
  CHECK_EQ(reader.offset(), CreateBlobRequest::fixed_size); }

namespace {

void put_host_blob(std::uint8_t *bytes, std::uint64_t blob_id)
{ put32(bytes, 0u, 0x010Cu);
  put32(bytes, 24u, 7u);
  put32(bytes, 28u, CreateBlobRequest::memory_host3d);
  put32(bytes, 32u, CreateBlobRequest::flag_mappable);
  put64(bytes, 40u, blob_id);
  put64(bytes, 48u, 0x10000u); }

}

TEST(create_blob_request_decode, a_placed_host_blob_reads_the_name_of_its_allocation_after_the_fixed_part)
{ const std::uint64_t kinds[] = {HostMemoryRequest(HostMemoryRequest::Kind::placed, 4u).encoded(),
                                 HostMemoryRequest(HostMemoryRequest::Kind::placed_heap, 0u).encoded()};
  for (const std::uint64_t kind : kinds) {
      std::uint8_t bytes[CreateBlobRequest::placed_size] = {};
      put_host_blob(bytes, kind);
      put64(bytes, CreateBlobRequest::fixed_size, 0x7F3A00001000ull);
      WireReader        reader(bytes, sizeof bytes);
      CreateBlobRequest request;
      CHECK_STATUS(request.decode(reader), Status::ok);
      CHECK_EQ(request.blob_id(), kind);
      CHECK_EQ(request.named(), 0x7F3A00001000ull);
      CHECK_EQ(reader.offset(), CreateBlobRequest::placed_size);
  } }

TEST(create_blob_request_decode, a_placed_host_blob_that_names_no_allocation_is_malformed)
{ const std::uint64_t placed = HostMemoryRequest(HostMemoryRequest::Kind::placed, 4u).encoded();
  std::uint8_t        bytes[CreateBlobRequest::placed_size] = {};
  put_host_blob(bytes, placed);
  WireReader        unnamed(bytes, sizeof bytes);
  CreateBlobRequest request;
  CHECK_STATUS(request.decode(unnamed), Status::malformed);
  put64(bytes, CreateBlobRequest::fixed_size, 0x44u);
  WireReader cut(bytes, CreateBlobRequest::placed_size - 1u);
  CHECK_STATUS(request.decode(cut), Status::malformed);
  WireReader fixed_only(bytes, CreateBlobRequest::fixed_size);
  CHECK_STATUS(request.decode(fixed_only), Status::malformed); }

TEST(create_blob_request_decode, only_a_placed_host3d_blob_reads_a_name)
{ const std::uint64_t placed = HostMemoryRequest(HostMemoryRequest::Kind::placed, 4u).encoded();
  const std::uint64_t upload = HostMemoryRequest(HostMemoryRequest::Kind::upload, 0u).encoded();
  std::uint8_t        bytes[CreateBlobRequest::placed_size] = {};
  put_host_blob(bytes, upload);
  put64(bytes, CreateBlobRequest::fixed_size, 0x44u);
  WireReader        not_placed(bytes, sizeof bytes);
  CreateBlobRequest request;
  CHECK_STATUS(request.decode(not_placed), Status::ok);
  CHECK_EQ(request.named(), 0u);
  CHECK_EQ(not_placed.offset(), CreateBlobRequest::fixed_size);
  put_host_blob(bytes, placed | std::uint64_t{1} << 32u);
  WireReader high_bits(bytes, sizeof bytes);
  CHECK_STATUS(request.decode(high_bits), Status::ok);
  CHECK_EQ(request.named(), 0u);
  CHECK_EQ(high_bits.offset(), CreateBlobRequest::fixed_size);
  put_host_blob(bytes, placed);
  put32(bytes, 28u, CreateBlobRequest::memory_host3d_guest);
  WireReader adopted(bytes, sizeof bytes);
  CHECK_STATUS(request.decode(adopted), Status::ok);
  CHECK_EQ(request.named(), 0u);
  CHECK_EQ(adopted.offset(), CreateBlobRequest::fixed_size); }

TEST(create_blob_request_decode, a_short_request_is_malformed)
{ std::uint8_t bytes[CreateBlobRequest::fixed_size - 1u] = {};
  WireReader reader(bytes, sizeof bytes);
  CreateBlobRequest request;
  CHECK_STATUS(request.decode(reader), Status::malformed); }

TEST(blob_request_decode_resource, reads_the_id_of_a_32_byte_request)
{ std::uint8_t bytes[32] = {};
  put32(bytes, 24u, 9u);
  put32(bytes, 28u, 0xFFFFFFFFu);
  WireReader reader(bytes, sizeof bytes);
  BlobRequest request;
  CHECK_STATUS(request.decode_resource(reader), Status::ok);
  CHECK_EQ(request.resource_id(), 9u);
  WireReader short_reader(bytes, 31u);
  CHECK_STATUS(request.decode_resource(short_reader), Status::malformed); }

TEST(blob_request_decode_map, reads_the_id_and_offset)
{ std::uint8_t bytes[40] = {};
  put32(bytes, 24u, 5u);
  put64(bytes, 32u, 0x20000u);
  WireReader reader(bytes, sizeof bytes);
  BlobRequest request;
  CHECK_STATUS(request.decode_map(reader), Status::ok);
  CHECK_EQ(request.resource_id(), 5u);
  CHECK_EQ(request.offset(), 0x20000u);
  WireReader short_reader(bytes, 39u);
  CHECK_STATUS(request.decode_map(short_reader), Status::malformed); }
