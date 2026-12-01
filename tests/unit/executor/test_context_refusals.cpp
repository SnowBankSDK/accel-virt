#include "core/log/driver_log.hpp"
#include "core/log/log_cadence.hpp"
#include "executor/context_refusals.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"

#include <cstdint>
#include <cstring>

using av::ContextRefusals;

namespace {

class Rig {
public:
    Rig() : sink(), log(sink, "t: "), refusals(log) {}

    av::RecordingLog sink;
    av::DriverLog    log;
    ContextRefusals  refusals;
};

}

TEST(context_refusals, a_refusal_names_the_api_the_reason_the_detail_and_how_many_of_its_kind)
{ Rig rig;
  rig.refusals.refuse(ContextRefusals::Reason::domain, "Vulkan", 7u);
  CHECK_EQ(rig.sink.lines(), 1u);
  CHECK(std::strstr(rig.sink.line(0u), "the Vulkan context is refused: ") != nullptr);
  CHECK(std::strstr(rig.sink.line(0u), "names no GPU this host runs") != nullptr);
  CHECK(std::strstr(rig.sink.line(0u), "(7), refusal 1 of this kind") != nullptr); }

TEST(context_refusals, every_reason_has_its_own_description)
{ Rig rig;
  rig.refusals.refuse(ContextRefusals::Reason::domain, "a", 0u);
  rig.refusals.refuse(ContextRefusals::Reason::options, "a", 0u);
  rig.refusals.refuse(ContextRefusals::Reason::share_api, "a", 0u);
  rig.refusals.refuse(ContextRefusals::Reason::sub_api_mask, "a", 0u);
  rig.refusals.refuse(ContextRefusals::Reason::no_backend, "a", 0u);
  rig.refusals.refuse(ContextRefusals::Reason::share_gone, "a", 0u);
  rig.refusals.refuse(ContextRefusals::Reason::bind, "a", 0u);
  rig.refusals.refuse(ContextRefusals::Reason::d3d11_device, "a", 0u);
  CHECK_EQ(rig.sink.lines(), 8u);
  CHECK_EQ(rig.sink.holding("names no GPU"), 1u);
  CHECK_EQ(rig.sink.holding("takes none"), 1u);
  CHECK_EQ(rig.sink.holding("cannot share"), 1u);
  CHECK_EQ(rig.sink.holding("does not run this API"), 1u);
  CHECK_EQ(rig.sink.holding("no backend serves"), 1u);
  CHECK_EQ(rig.sink.holding("not live on this GPU"), 1u);
  CHECK_EQ(rig.sink.holding("would not start"), 1u);
  CHECK_EQ(rig.sink.holding("Direct3D 11 host device"), 1u);
  CHECK_EQ(rig.sink.holding("unknown"), 0u);
  CHECK_EQ(rig.sink.holding("refusal 1 of this kind"), 8u); }

TEST(context_refusals, a_repeated_reason_speaks_first_a_few_times_then_only_on_the_cadence)
{ Rig rig;
  const std::uint64_t repeats = av::LogCadence::then_every;
  for (std::uint64_t index = 0u; index < repeats; index++)
      rig.refusals.refuse(ContextRefusals::Reason::bind, "OpenGL", index);
  CHECK_EQ(rig.sink.lines(), static_cast<std::uint32_t>(av::LogCadence::spoken_first) + 1u);
  CHECK_EQ(rig.sink.holding("refusal 4 of this kind"), 1u);
  CHECK_EQ(rig.sink.holding("refusal 5 of this kind"), 0u);
  CHECK_EQ(rig.sink.holding("refusal 128 of this kind"), 1u); }

TEST(context_refusals, each_reason_keeps_its_own_count)
{ Rig rig;
  for (std::uint32_t index = 0u; index < 10u; index++)
      rig.refusals.refuse(ContextRefusals::Reason::options, "OpenCL", 1u);
  rig.refusals.refuse(ContextRefusals::Reason::share_gone, "OpenCL", 2u);
  CHECK_EQ(rig.sink.lines(), 5u);
  CHECK(std::strstr(rig.sink.line(4u), "not live on this GPU, sharing (2), refusal 1 of this kind") != nullptr); }

TEST(context_refusals, a_reason_past_the_table_is_dropped_without_a_line)
{ Rig rig;
  rig.refusals.refuse(ContextRefusals::Reason::count, "Vulkan", 1u);
  rig.refusals.refuse(static_cast<ContextRefusals::Reason>(99u), "Vulkan", 1u);
  CHECK_EQ(rig.sink.lines(), 0u); }
