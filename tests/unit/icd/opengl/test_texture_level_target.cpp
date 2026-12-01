#include "harness/framework/test_registry.hpp"
#include "icd/opengl/texture_level_target.hpp"

#include <cstdint>

using av::glicd::TextureLevelTarget;

TEST(texture_level_target, a_target_has_the_dimensions_its_levels_can_have_and_an_unknown_one_has_three)
{ struct Row { std::uint32_t target; std::uint32_t dimensions; };
  const Row rows[] = {
      {0x0DE0u, 1u}, {0x0DE1u, 2u}, {0x84F5u, 2u}, {0x8C18u, 2u}, {0x8514u, 3u}, {0x8515u, 2u}, {0x8516u, 2u},
      {0x8519u, 2u}, {0x851Au, 2u}, {0x851Bu, 3u}, {0x806Fu, 3u}, {0x8C1Au, 3u}, {0x9009u, 3u}, {0x8513u, 3u},
      {0x9100u, 3u}, {0x0000u, 3u},
  };
  for (const Row &row : rows) CHECK_EQ(TextureLevelTarget(row.target).dimensions(), row.dimensions); }
