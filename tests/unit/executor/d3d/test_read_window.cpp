#include "executor/d3d/mapped_rows.hpp"
#include "executor/d3d/read_window.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/d3d/dxgi_format_layout.hpp"

#include <cstdint>

using av::DxgiFormatLayout;
using av::ReadWindow;

namespace {

class RecordedRows final : public av::MappedRows {
public:
    struct Copy {
        std::uint64_t to;
        std::uint64_t offset;
        std::uint64_t size;
    };

    explicit RecordedRows(const std::uint8_t *data) : data_(data), count_(0u) {}
    void open(const std::uint8_t *) override {}
    void copy(std::uint8_t *to, std::uint64_t offset, std::uint64_t size) const override
    { if (count_ < most) copies_[count_] = {static_cast<std::uint64_t>(to - data_), offset, size};
      count_++; }

    std::uint32_t count() const { return count_; }
    const Copy   &at(std::uint32_t index) const { return copies_[index]; }

private:
    static constexpr std::uint32_t most = 32u;

    const std::uint8_t   *data_;
    mutable Copy          copies_[most] = {};
    mutable std::uint32_t count_;
};

std::uint8_t out[4096];

bool same(const D3D11_BOX &box, UINT left, UINT top, UINT front, UINT right, UINT bottom, UINT back)
{
    return box.left == left && box.top == top && box.front == front && box.right == right && box.bottom == bottom &&
           box.back == back;
}

}

TEST(read_window, a_read_of_some_bytes_of_a_buffer_stages_those_bytes_alone)
{ const DxgiFormatLayout bytes(DXGI_FORMAT_UNKNOWN);
  const ReadWindow window(bytes, true, 4096u, 1u, 1u, 100u, 16u);
  D3D11_BOX box = {};
  window.box(box);
  CHECK(same(box, 100u, 0u, 0u, 116u, 1u, 1u));
  CHECK_EQ(window.total(), 4096u);
  RecordedRows rows(out);
  CHECK_EQ(window.copy(rows, out, 0u, 0u), 16u);
  CHECK_EQ(rows.count(), 1u);
  CHECK_EQ(rows.at(0u).to, 0u);
  CHECK_EQ(rows.at(0u).offset, 0u);
  CHECK_EQ(rows.at(0u).size, 16u); }

TEST(read_window, a_read_past_the_end_stages_the_last_byte_and_copies_nothing)
{ const DxgiFormatLayout bytes(DXGI_FORMAT_UNKNOWN);
  const ReadWindow window(bytes, true, 4096u, 1u, 1u, 5000u, 16u);
  D3D11_BOX box = {};
  window.box(box);
  CHECK(same(box, 4095u, 0u, 0u, 4096u, 1u, 1u));
  RecordedRows rows(out);
  CHECK_EQ(window.copy(rows, out, 0u, 0u), 0u);
  CHECK_EQ(rows.count(), 0u); }

TEST(read_window, a_read_of_a_texture_stages_the_rows_it_spans_and_copies_through_the_staged_pitch)
{ const DxgiFormatLayout texels(DXGI_FORMAT_R8G8B8A8_UNORM);
  const ReadWindow window(texels, false, 64u, 64u, 1u, 300u, 600u);
  D3D11_BOX box = {};
  window.box(box);
  CHECK(same(box, 0u, 1u, 0u, 64u, 4u, 1u));
  CHECK_EQ(window.row_bytes(), 256u);
  CHECK_EQ(window.slice_bytes(), 64u * 256u);
  RecordedRows rows(out);
  CHECK_EQ(window.copy(rows, out, 512u, 0u), 600u);
  CHECK_EQ(rows.count(), 3u);
  CHECK_EQ(rows.at(0u).to, 0u);
  CHECK_EQ(rows.at(0u).offset, 44u);
  CHECK_EQ(rows.at(0u).size, 212u);
  CHECK_EQ(rows.at(1u).to, 212u);
  CHECK_EQ(rows.at(1u).offset, 512u);
  CHECK_EQ(rows.at(1u).size, 256u);
  CHECK_EQ(rows.at(2u).to, 468u);
  CHECK_EQ(rows.at(2u).offset, 1024u);
  CHECK_EQ(rows.at(2u).size, 132u); }

TEST(read_window, a_block_compressed_window_covers_whole_block_rows_and_stops_at_the_height)
{ const DxgiFormatLayout blocks(DXGI_FORMAT_BC1_UNORM);
  const ReadWindow middle(blocks, false, 16u, 10u, 1u, 40u, 8u);
  D3D11_BOX box = {};
  middle.box(box);
  CHECK(same(box, 0u, 4u, 0u, 16u, 8u, 1u));
  const ReadWindow last(blocks, false, 16u, 10u, 1u, 64u, 32u);
  last.box(box);
  CHECK(same(box, 0u, 8u, 0u, 16u, 10u, 1u));
  CHECK_EQ(last.total(), 96u); }

TEST(read_window, a_read_of_a_volume_stages_the_slices_it_spans_whole)
{ const DxgiFormatLayout texels(DXGI_FORMAT_R8G8B8A8_UNORM);
  const ReadWindow window(texels, false, 8u, 8u, 4u, 300u, 300u);
  D3D11_BOX box = {};
  window.box(box);
  CHECK(same(box, 0u, 0u, 1u, 8u, 8u, 3u));
  RecordedRows rows(out);
  CHECK_EQ(window.copy(rows, out, 64u, 1024u), 300u);
  CHECK(rows.count() >= 2u);
  CHECK_EQ(rows.at(0u).to, 0u);
  CHECK_EQ(rows.at(0u).offset, 64u + 12u);
  CHECK_EQ(rows.at(0u).size, 20u);
  const RecordedRows::Copy &into_second = rows.at(rows.count() - 1u);
  CHECK_EQ(into_second.offset, 1024u + 2u * 64u);
  CHECK_EQ(into_second.to + into_second.size, 300u); }

TEST(read_window, a_planar_subresource_and_a_read_with_no_end_stage_everything)
{ const DxgiFormatLayout planes(DXGI_FORMAT_NV12);
  const ReadWindow planar(planes, false, 64u, 64u, 1u, 4096u, 16u);
  D3D11_BOX box = {};
  planar.box(box);
  CHECK(same(box, 0u, 0u, 0u, 64u, 64u, 1u));
  const DxgiFormatLayout texels(DXGI_FORMAT_R8G8B8A8_UNORM);
  const ReadWindow endless(texels, false, 64u, 64u, 1u, 10u, UINT64_MAX);
  endless.box(box);
  CHECK(same(box, 0u, 0u, 0u, 64u, 64u, 1u));
  CHECK_EQ(endless.total(), 64u * 256u); }

TEST(read_window, an_empty_subresource_stages_its_extent_and_copies_nothing)
{ const DxgiFormatLayout bytes(DXGI_FORMAT_UNKNOWN);
  const ReadWindow window(bytes, true, 0u, 1u, 1u, 0u, 16u);
  D3D11_BOX box = {};
  window.box(box);
  CHECK(same(box, 0u, 0u, 0u, 0u, 1u, 1u));
  RecordedRows rows(out);
  CHECK_EQ(window.copy(rows, out, 0u, 0u), 0u);
  CHECK_EQ(window.total(), 0u); }

TEST(read_window, the_origin_is_where_the_window_begins_in_the_whole_subresource)
{ const DxgiFormatLayout bytes(DXGI_FORMAT_UNKNOWN), texels(DXGI_FORMAT_R8G8B8A8_UNORM), planes(DXGI_FORMAT_NV12);
  CHECK_EQ(ReadWindow(bytes, true, 4096u, 1u, 1u, 100u, 16u).origin(4096u, 4096u), 100u);
  CHECK_EQ(ReadWindow(texels, false, 64u, 64u, 1u, 300u, 600u).origin(512u, 512u * 64u), 512u);
  CHECK_EQ(ReadWindow(texels, false, 8u, 8u, 4u, 300u, 300u).origin(64u, 1024u), 1024u);
  CHECK_EQ(ReadWindow(planes, false, 64u, 64u, 1u, 4096u, 16u).origin(64u, 6144u), 0u); }
