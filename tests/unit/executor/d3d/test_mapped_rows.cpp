#include "executor/d3d/copied_rows.hpp"
#include "executor/d3d/streamed_rows.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstring>

using av::CopiedRows;
using av::MappedRows;
#if defined(__x86_64__)
using av::StreamedRows;
#endif

namespace {

struct Bytes {
    alignas(64) std::uint8_t source[16400];
    alignas(64) std::uint8_t copied[16400];

    Bytes()
    {
        for (std::uint32_t at = 0u; at < sizeof source; at++)
            source[at] = static_cast<std::uint8_t>(at * 131u + (at >> 8u) * 7u + 1u);
        std::memset(copied, 0xEE, sizeof copied);
    }
};

bool copies_exactly(MappedRows &rows, std::uint32_t start, std::uint32_t size)
{
    Bytes bytes;
    rows.open(bytes.source);
    rows.copy(bytes.copied + 1u, start, size);
    return std::memcmp(bytes.copied + 1u, bytes.source + start, size) == 0 && bytes.copied[0] == 0xEEu &&
           bytes.copied[1u + size] == 0xEEu;
}

bool copies_in_two_pieces(MappedRows &rows, std::uint32_t start, std::uint32_t size, std::uint32_t first)
{
    Bytes bytes;
    rows.open(bytes.source);
    rows.copy(bytes.copied, start, first);
    rows.copy(bytes.copied + first, start + first, size - first);
    return std::memcmp(bytes.copied, bytes.source + start, size) == 0 && bytes.copied[size] == 0xEEu;
}

class BothCopies {
public:
    BothCopies();

    MappedRows *const *begin() const;
    MappedRows *const *end() const;

private:
    CopiedRows copied_;
#if defined(__x86_64__)
    StreamedRows streamed_;
    MappedRows *rows_[2];
#else
    MappedRows *rows_[1];
#endif
};

#if defined(__x86_64__)
BothCopies::BothCopies() : copied_(), streamed_(), rows_{&streamed_, &copied_} {}
#else
BothCopies::BothCopies() : copied_(), rows_{&copied_} {}
#endif

MappedRows *const *BothCopies::begin() const { return rows_; }

MappedRows *const *BothCopies::end() const { return rows_ + sizeof rows_ / sizeof rows_[0]; }

}

TEST(mapped_rows, a_row_is_copied_whole_from_every_cache_line_offset_and_length_by_both_copies)
{ for (MappedRows *rows : BothCopies())
      for (std::uint32_t start = 0u; start < 64u; start++)
          for (std::uint32_t size = 0u; size <= 200u; size++) CHECK(copies_exactly(*rows, start, size)); }

TEST(mapped_rows, a_row_read_in_two_pieces_split_anywhere_is_copied_whole_by_both_copies)
{ for (MappedRows *rows : BothCopies()) {
      for (std::uint32_t start = 0u; start < 16u; start++)
          for (std::uint32_t first = 0u; first <= 150u; first++) CHECK(copies_in_two_pieces(*rows, start, 150u, first));
      CHECK(copies_in_two_pieces(*rows, 4u, 7680u, 2307u));
      CHECK(copies_in_two_pieces(*rows, 0u, 5120u, 5119u));
  } }

TEST(mapped_rows, rows_of_1280_1920_and_4096_pixels_are_copied_whole_by_both_copies)
{ for (MappedRows *rows : BothCopies()) {
      CHECK(copies_exactly(*rows, 0u, 5120u));
      CHECK(copies_exactly(*rows, 0u, 7680u));
      CHECK(copies_exactly(*rows, 4u, 7680u));
      CHECK(copies_exactly(*rows, 20u, 16384u));
  } }
