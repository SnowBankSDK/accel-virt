#include "core/support/status.hpp"
#include "device/memory/blob_window.hpp"
#include "harness/framework/guarded_buffer.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <vector>

using av::BlobWindow;
using av::GuardedBuffer;
using av::Status;

namespace av {

struct BlobWindowProbe {
    static void miscount(BlobWindow &window) { window.length_ += 1u; }
    static void lose_pointers(BlobWindow &window) { window.pointers_ = nullptr; }
    static void lose_lengths(BlobWindow &window) { window.lengths_ = nullptr; }
    static std::uint32_t visits(const BlobWindow &window, std::uint64_t offset, std::uint32_t &extent)
    {
        std::uint64_t start = 0u;
        std::uint32_t visited = 0u;
        extent = window.locate(offset, start, visited);
        return visited;
    }
};

}

namespace {
class Extents {
public:
    Extents() : first_{0u, 1u, 2u}, second_{3u}, third_{4u, 5u, 6u, 7u},
                pointers_{first_, second_, third_}, lengths_{3u, 1u, 4u} {}
    BlobWindow window() const { return BlobWindow(pointers_, lengths_, starts_, 3u, 8u); }
    BlobWindow unindexed() const { return BlobWindow(pointers_, lengths_, 3u, 8u); }
    std::uint8_t byte(std::uint32_t index) const
    {
        return index < 3u ? first_[index] : index < 4u ? second_[0] : third_[index - 4u];
    }

private:
    std::uint8_t  first_[3];
    std::uint8_t  second_[1];
    std::uint8_t  third_[4];
    void         *pointers_[3];
    std::uint64_t lengths_[3];
    std::uint64_t starts_[3] = {0u, 3u, 4u};
};

}

TEST(blob_window_read, copies_across_every_extent)
{ const Extents extents;
  const BlobWindow window = extents.window();
  CHECK_EQ(window.length(), 8u);
  CHECK(window.invariants_hold());
  for (std::uint64_t offset = 0u; offset < 8u; offset++) {
      for (std::uint64_t count = 0u; offset + count <= 8u; count++) {
          GuardedBuffer buffer(static_cast<std::size_t>(count));
          CHECK_STATUS(window.read(offset, buffer.data(), static_cast<std::size_t>(count)), Status::ok);
          for (std::uint64_t i = 0u; i < count; i++) CHECK_EQ(buffer.data()[i], offset + i);
          CHECK(buffer.guards_intact());
      }
  } }

TEST(blob_window_write, lands_across_every_extent)
{ Extents extents;
  const BlobWindow window = extents.window();
  const std::uint8_t pattern[6] = {0xA0u, 0xA1u, 0xA2u, 0xA3u, 0xA4u, 0xA5u};
  CHECK_STATUS(window.write(1u, pattern, sizeof pattern), Status::ok);
  CHECK_EQ(extents.byte(0u), 0u);
  for (std::uint32_t i = 0u; i < 6u; i++) CHECK_EQ(extents.byte(1u + i), 0xA0u + i);
  CHECK_EQ(extents.byte(7u), 7u); }

TEST(blob_window_read, a_range_outside_the_blob_copies_nothing)
{ const Extents extents;
  const BlobWindow window = extents.window();
  struct Case { std::uint64_t offset; std::size_t count; };
  const Case cases[] = {{8u, 1u}, {7u, 2u}, {0u, 9u}, {9u, 0u}, {~std::uint64_t{0}, 2u},
                        {1u, ~std::size_t{0}}};
  for (const Case &c : cases) {
      std::uint8_t destination[2] = {0xEEu, 0xEEu};
      CHECK_STATUS(window.read(c.offset, destination, c.count), Status::invalid_parameter);
      CHECK_EQ(destination[0], 0xEEu);
      CHECK_STATUS(window.write(c.offset, destination, c.count), Status::invalid_parameter);
  }
  for (std::uint32_t i = 0u; i < 8u; i++) CHECK_EQ(extents.byte(i), i);
  std::uint8_t nothing = 0u;
  CHECK_STATUS(window.read(8u, &nothing, 0u), Status::ok); }

TEST(blob_window, an_empty_window_holds_nothing)
{ const BlobWindow window;
  CHECK_EQ(window.length(), 0u);
  CHECK(window.invariants_hold());
  std::uint8_t byte = 0u;
  CHECK_STATUS(window.read(0u, &byte, 1u), Status::invalid_parameter);
  CHECK_STATUS(window.read(0u, &byte, 0u), Status::ok); }

TEST(blob_window_invariants, a_length_other_than_the_extents_sum_is_detected)
{ const Extents extents;
  BlobWindow window = extents.window();
  av::BlobWindowProbe::miscount(window);
  CHECK(!window.invariants_hold());
  BlobWindow lost = extents.window();
  av::BlobWindowProbe::lose_pointers(lost);
  CHECK(!lost.invariants_hold());
  BlobWindow lengthless = extents.window();
  av::BlobWindowProbe::lose_lengths(lengthless);
  CHECK(!lengthless.invariants_hold()); }

TEST(blob_window_extent, answers_each_extent_in_order_and_nothing_past_the_last)
{ const Extents extents;
  const BlobWindow window = extents.window();
  CHECK_EQ(window.extents(), 3u);
  const std::uint64_t lengths[] = {3u, 1u, 4u};
  const std::uint8_t  first_bytes[] = {0u, 3u, 4u};
  for (std::uint32_t index = 0u; index < 3u; index++) {
      std::uint64_t bytes = 0u;
      const void *const pointer = window.extent(index, bytes);
      CHECK_EQ(bytes, lengths[index]);
      CHECK(pointer != nullptr);
      CHECK_EQ(static_cast<const std::uint8_t *>(pointer)[0], first_bytes[index]);
  }
  const std::uint32_t past[] = {3u, 4u, 0xFFFFFFFFu};
  for (const std::uint32_t index : past) {
      std::uint64_t bytes = 99u;
      CHECK(window.extent(index, bytes) == nullptr);
      CHECK_EQ(bytes, 0u);
  }
  std::uint64_t bytes = 99u;
  CHECK_EQ(BlobWindow().extents(), 0u);
  CHECK(BlobWindow().extent(0u, bytes) == nullptr);
  CHECK_EQ(bytes, 0u); }

namespace {
class Words {
public:
    Words() : first_{0x1111111111111111u}, second_{0x2222222222222222u}, split_{},
              pointers_{first_, second_, split_, split_ + 4u}, lengths_{8u, 8u, 4u, 4u} {}
    BlobWindow    window() const { return BlobWindow(pointers_, lengths_, starts_, 4u, 24u); }
    std::uint64_t first() const { return first_[0]; }
    std::uint64_t second() const { return second_[0]; }
    std::uint8_t *split() { return split_; }

private:
    std::uint64_t first_[1];
    std::uint64_t second_[1];
    alignas(8) std::uint8_t split_[8];
    void         *pointers_[4];
    std::uint64_t lengths_[4];
    std::uint64_t starts_[4] = {0u, 8u, 16u, 20u};
};

}

TEST(blob_window_word, loads_and_stores_a_whole_aligned_word_of_one_extent)
{ Words words;
  const BlobWindow window = words.window();
  std::uint64_t value = 0u;
  CHECK_STATUS(window.load_u64(0u, value), Status::ok);
  CHECK(value == 0x1111111111111111u);
  CHECK_STATUS(window.load_u64(8u, value), Status::ok);
  CHECK(value == 0x2222222222222222u);
  CHECK_STATUS(window.store_u64(8u, 0x0123456789ABCDEFu), Status::ok);
  CHECK(words.second() == 0x0123456789ABCDEFu);
  CHECK(words.first() == 0x1111111111111111u); }

TEST(blob_window_word, a_word_split_misaligned_or_outside_is_neither_loaded_nor_stored)
{ Words words;
  const BlobWindow window = words.window();
  const std::uint64_t offsets[] = {16u, 4u, 1u, 20u, 24u, ~std::uint64_t{0}};
  for (const std::uint64_t offset : offsets) {
      std::uint64_t value = 0xEEu;
      CHECK_STATUS(window.load_u64(offset, value), Status::invalid_parameter);
      CHECK(value == 0xEEu);
      CHECK_STATUS(window.store_u64(offset, 0x99u), Status::invalid_parameter);
  }
  for (std::uint32_t i = 0u; i < 8u; i++) CHECK_EQ(words.split()[i], 0u);
  CHECK(words.first() == 0x1111111111111111u);
  CHECK(words.second() == 0x2222222222222222u);
  alignas(8) std::uint8_t wide[16] = {};
  void *const         pointer = wide;
  const std::uint64_t length = sizeof wide;
  const BlobWindow    one(&pointer, &length, 1u, sizeof wide);
  std::uint64_t       value = 0xEEu;
  CHECK_STATUS(one.load_u64(3u, value), Status::invalid_parameter);
  CHECK_STATUS(one.store_u64(3u, 0x99u), Status::invalid_parameter);
  CHECK(value == 0xEEu);
  for (const std::uint8_t byte : wide) CHECK_EQ(byte, 0u);
  CHECK_STATUS(BlobWindow().load_u64(0u, value), Status::invalid_parameter); }

namespace {

constexpr std::uint32_t page_extents = 4096u;

class Pages {
public:
    explicit Pages(bool uniform)
        : bytes_(page_extents * 16u), pointers_(page_extents), lengths_(page_extents), starts_(page_extents)
    {
        std::uint64_t at = 0u;
        for (std::uint32_t index = 0u; index < page_extents; index++) {
            lengths_[index] = uniform ? 16u : (index % 2u == 0u ? 8u : 24u);
            starts_[index] = at;
            pointers_[index] = bytes_.data() + at;
            at += lengths_[index];
        }
        for (std::uint64_t offset = 0u; offset < bytes_.size(); offset++)
            bytes_[offset] = static_cast<std::uint8_t>(offset * 7u);
    }
    BlobWindow window() const
    {
        return BlobWindow(pointers_.data(), lengths_.data(), starts_.data(), page_extents, bytes_.size());
    }
    BlobWindow unindexed() const { return BlobWindow(pointers_.data(), lengths_.data(), page_extents, bytes_.size()); }
    std::uint64_t start(std::uint32_t index) const { return starts_[index]; }

private:
    std::vector<std::uint8_t>  bytes_;
    std::vector<void *>        pointers_;
    std::vector<std::uint64_t> lengths_;
    std::vector<std::uint64_t> starts_;
};

std::uint8_t expected(std::uint64_t offset) { return static_cast<std::uint8_t>(offset * 7u); }

}

TEST(blob_window_locate, uniform_extents_are_found_by_division_visiting_one_extent)
{ const Pages pages(true);
  const BlobWindow window = pages.window();
  CHECK(window.invariants_hold());
  const BlobWindow unindexed = pages.unindexed();
  CHECK(unindexed.invariants_hold());
  const std::uint64_t offsets[] = {0u, 15u, 16u, 2048u * 16u + 3u, page_extents * 16u - 1u};
  for (const std::uint64_t offset : offsets) {
      std::uint32_t extent = 0u;
      CHECK_EQ(av::BlobWindowProbe::visits(window, offset, extent), 1u);
      CHECK_EQ(extent, static_cast<std::uint32_t>(offset / 16u));
      CHECK_EQ(av::BlobWindowProbe::visits(unindexed, offset, extent), 1u);
      CHECK_EQ(extent, static_cast<std::uint32_t>(offset / 16u));
  }
  std::uint8_t span[40] = {};
  const std::uint64_t from = page_extents * 16u - sizeof span;
  CHECK_STATUS(unindexed.read(from, span, sizeof span), Status::ok);
  for (std::uint64_t i = 0u; i < sizeof span; i++) CHECK_EQ(span[i], expected(from + i)); }

TEST(blob_window_locate, a_short_last_extent_keeps_the_window_uniform)
{ std::uint8_t first[8] = {}, second[8] = {}, last[3] = {1u, 2u, 3u};
  void *const         pointers[] = {first, second, last};
  const std::uint64_t lengths[] = {8u, 8u, 3u};
  const BlobWindow    window(pointers, lengths, 3u, 19u);
  CHECK(window.invariants_hold());
  std::uint32_t extent = 0u;
  CHECK_EQ(av::BlobWindowProbe::visits(window, 18u, extent), 1u);
  CHECK_EQ(extent, 2u);
  std::uint8_t byte = 0u;
  CHECK_STATUS(window.read(18u, &byte, 1u), Status::ok);
  CHECK_EQ(byte, 3u);
  const std::uint64_t longer_last[] = {8u, 8u, 9u};
  const std::uint64_t shorter_middle[] = {8u, 7u, 8u};
  const BlobWindow    long_tail(pointers, longer_last, 3u, 25u);
  const BlobWindow    short_middle(pointers, shorter_middle, 3u, 23u);
  CHECK(!long_tail.invariants_hold());
  CHECK(!short_middle.invariants_hold());
  CHECK_STATUS(long_tail.read(0u, &byte, 1u), Status::invalid_parameter);
  CHECK_STATUS(short_middle.read(0u, &byte, 1u), Status::invalid_parameter);
  CHECK_STATUS(short_middle.read(0u, &byte, 0u), Status::ok); }

TEST(blob_window_locate, ragged_extents_are_found_by_binary_search_in_log_visits)
{ const Pages pages(false);
  const BlobWindow window = pages.window();
  CHECK(window.invariants_hold());
  const std::uint32_t targets[] = {0u, 1u, 2u, 2047u, 2048u, page_extents - 2u, page_extents - 1u};
  for (const std::uint32_t target : targets) {
      const BlobWindow cold = pages.window();
      std::uint32_t    extent = 0u;
      CHECK(av::BlobWindowProbe::visits(cold, pages.start(target), extent) <= 13u);
      CHECK_EQ(extent, target);
      CHECK(av::BlobWindowProbe::visits(cold, pages.start(target) + (target % 2u == 0u ? 7u : 23u), extent) <= 13u);
      CHECK_EQ(extent, target);
  } }

TEST(blob_window_locate, a_ragged_window_without_starts_reads_nothing)
{ const Pages pages(false);
  const BlobWindow unindexed = pages.unindexed();
  CHECK(!unindexed.invariants_hold());
  std::uint8_t byte = 0xEEu;
  CHECK_STATUS(unindexed.read(0u, &byte, 1u), Status::invalid_parameter);
  CHECK_STATUS(unindexed.write(0u, &byte, 1u), Status::invalid_parameter);
  std::uint64_t value = 0u;
  CHECK_STATUS(unindexed.load_u64(0u, value), Status::invalid_parameter);
  CHECK_EQ(byte, 0xEEu);
  CHECK_STATUS(unindexed.read(0u, &byte, 0u), Status::ok);
  const Extents extents;
  CHECK(!extents.unindexed().invariants_hold()); }

TEST(blob_window_locate, the_extent_an_access_ended_in_is_found_first_by_the_next)
{ const Pages pages(false);
  const BlobWindow window = pages.window();
  std::uint32_t extent = 0u;
  std::uint8_t  bytes[20] = {};
  for (std::uint64_t offset = 0u; offset + sizeof bytes <= 4096u; offset += sizeof bytes) {
      CHECK_STATUS(window.read(offset, bytes, sizeof bytes), Status::ok);
      for (std::uint64_t i = 0u; i < sizeof bytes; i++) CHECK_EQ(bytes[i], expected(offset + i));
      CHECK_EQ(av::BlobWindowProbe::visits(window, offset + sizeof bytes - 1u, extent), 1u);
  }
  CHECK(av::BlobWindowProbe::visits(window, pages.start(3000u), extent) > 1u);
  CHECK_EQ(extent, 3000u);
  std::uint64_t value = 0u;
  CHECK_STATUS(window.load_u64(pages.start(3001u), value), Status::ok);
  CHECK_EQ(av::BlobWindowProbe::visits(window, pages.start(3001u) + 23u, extent), 1u);
  CHECK_EQ(extent, 3001u);
  CHECK(av::BlobWindowProbe::visits(window, 5u, extent) > 1u);
  CHECK_EQ(extent, 0u);
  CHECK(window.invariants_hold()); }

TEST(blob_window_locate, empty_extents_between_ragged_ones_are_stepped_over)
{ std::uint8_t first[3] = {1u, 2u, 3u}, last[5] = {4u, 5u, 6u, 7u, 8u};
  void *const         pointers[] = {first, nullptr, last, nullptr};
  const std::uint64_t lengths[] = {3u, 0u, 5u, 0u};
  const std::uint64_t starts[] = {0u, 3u, 3u, 8u};
  const BlobWindow    window(pointers, lengths, starts, 4u, 8u);
  CHECK(window.invariants_hold());
  std::uint8_t bytes[8] = {};
  CHECK_STATUS(window.read(0u, bytes, sizeof bytes), Status::ok);
  for (std::uint32_t i = 0u; i < 8u; i++) CHECK_EQ(bytes[i], i + 1u);
  std::uint32_t extent = 0u;
  static_cast<void>(av::BlobWindowProbe::visits(window, 3u, extent));
  CHECK_EQ(extent, 2u);
  const std::uint64_t wrong_starts[] = {0u, 3u, 4u, 8u};
  CHECK(!BlobWindow(pointers, lengths, wrong_starts, 4u, 8u).invariants_hold());
  const std::uint64_t empty_first[] = {0u, 3u, 5u, 0u};
  const std::uint64_t empty_first_starts[] = {0u, 0u, 3u, 8u};
  void *const         shifted[] = {nullptr, first, last, nullptr};
  const BlobWindow    leading(shifted, empty_first, empty_first_starts, 4u, 8u);
  CHECK(leading.invariants_hold());
  CHECK_STATUS(leading.read(2u, bytes, 2u), Status::ok);
  CHECK_EQ(bytes[0], 3u);
  CHECK_EQ(bytes[1], 4u); }
