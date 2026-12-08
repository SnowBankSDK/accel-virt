#include "executor/gpu_work_window.hpp"
#include "executor/monotonic_clock.hpp"
#include "executor/opencl/cl_device_memory.hpp"
#include "executor/opencl/cl_guest_queue_wait.hpp"
#include "executor/opencl/cl_queue_wait.hpp"
#include "executor/opencl/cl_user_events.hpp"
#include "executor/opencl/copied_gl_sharing.hpp"
#include "executor/vram_ledger.hpp"
#include "executor/opengl/gl_context_attributes.hpp"
#include "executor/shim/gl_context.hpp"
#include "executor/shim/gl_object_bytes.hpp"
#include "executor/shim/gl_renderbuffer_texture.hpp"
#include "harness/executor/claim_return.hpp"
#include "harness/executor/host_gl_rig.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <CL/cl_gl.h>
#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" const char *av_test_asan_options(void);
extern "C" const char *av_test_asan_options(void)
{
    return "protect_shadow_gap=0:detect_leaks=0";
}

extern "C" const char *__lsan_default_suppressions(void);
extern "C" const char *__lsan_default_suppressions(void)
{
    return "leak:libOpenCL\n"
           "leak:intelocl\n"
           "leak:libigdrcl\n"
           "leak:libEGL\n"
           "leak:libGLX\n"
           "leak:libnvidia\n"
           "leak:iris_dri\n"
           "leak:libdbus-1\n"
           "leak:libglapi\n"
           "leak:libgallium\n"
           "leak:libLLVM\n"
           "leak:libz\n";
}

using av::CopiedGlSharing;
using av::HostGlRig;

namespace {

constexpr std::uint32_t gl_texture_1d = 0x0DE0u, gl_texture_2d = 0x0DE1u, gl_texture_3d = 0x806Fu,
                        gl_texture_1d_array = 0x8C18u, gl_texture_2d_array = 0x8C1Au,
                        gl_texture_rectangle = 0x84F5u, gl_cube_negative_y = 0x8518u;
constexpr std::uint32_t gl_rgba8 = 0x8058u, gl_rgba32f = 0x8814u, gl_r32ui = 0x8236u, gl_rg8 = 0x822Bu,
                        gl_r16 = 0x822Au, gl_rgb8 = 0x8051u;
constexpr std::uint32_t gl_rgba = 0x1908u, gl_rg = 0x8227u, gl_red = 0x1903u, gl_red_integer = 0x8D94u,
                        gl_rgb = 0x1907u;
constexpr std::uint32_t gl_unsigned_byte = 0x1401u, gl_unsigned_short = 0x1403u, gl_unsigned_int = 0x1405u,
                        gl_float = 0x1406u;

class Vehicle {
public:
    explicit Vehicle(HostGlRig &rig) : context_(), objects_(), textures_()
    {
        const av::GlContextAttributes plain(nullptr);
        if (!rig.ready() || !context_.open(rig.display(), plain, &rig.gl())) return;
        objects_.configure(context_);
        textures_.configure(context_, rig.display());
    }
    ~Vehicle()
    {
        objects_.give_back();
        textures_.give_back();
        context_.close();
    }
    Vehicle(const Vehicle &) = delete;
    Vehicle &operator=(const Vehicle &) = delete;

    bool                       ready() const { return objects_.moves_bytes() && textures_.makes_textures(); }
    av::GlObjectBytes         &objects() { return objects_; }
    av::GlRenderbufferTexture &textures() { return textures_; }

private:
    av::GlContext             context_;
    av::GlObjectBytes         objects_;
    av::GlRenderbufferTexture textures_;
};

constexpr std::size_t buffer_bytes = 4096u;

struct GuestWaits {
    explicit GuestWaits(av::MockPlatform &platform) : clock(), queue_wait(clock), gates(platform), guest(queue_wait, gates)
    {}
    GuestWaits(const GuestWaits &) = delete;
    GuestWaits &operator=(const GuestWaits &) = delete;

    av::MonotonicClock   clock;
    av::ClQueueWait      queue_wait;
    av::ClUserEvents     gates;
    av::ClGuestQueueWait guest;
};

std::uint8_t pattern(std::size_t at, std::uint8_t seed) { return static_cast<std::uint8_t>((at * 7u + seed) % 251u); }

void fill(std::uint8_t *bytes, std::size_t count, std::uint8_t seed)
{
    for (std::size_t at = 0u; at < count; at++) bytes[at] = pattern(at, seed);
}

bool filled(const std::uint8_t *bytes, std::size_t count, std::uint8_t seed)
{
    for (std::size_t at = 0u; at < count; at++)
        if (bytes[at] != pattern(at, seed)) return false;
    return true;
}

}

TEST(copied_gl_sharing_device, a_buffer_s_bytes_cross_at_the_acquire_and_come_back_at_the_release)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) { std::fprintf(stderr, "no OpenCL and EGL GPU here\n"); return; }
  av::MockPlatform platform;
  av::ClDeviceMemory memory(platform);
  GuestWaits waits(platform);
  CopiedGlSharing sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  static std::uint8_t bytes[buffer_bytes];
  fill(bytes, sizeof bytes, 1u);
  const std::uint32_t name = rig.buffer(bytes, sizeof bytes);
  cl_int              error = CL_INVALID_VALUE;
  cl_mem const        mem = sharing.from_buffer(rig.context(), CL_MEM_READ_WRITE, name, &error);
  CHECK(mem != nullptr);
  CHECK_EQ(error, CL_SUCCESS);
  CHECK_EQ(sharing.mirrors(), 1u);
  std::size_t size = 0u;
  CHECK_EQ(::clGetMemObjectInfo(mem, CL_MEM_SIZE, sizeof size, &size, nullptr), CL_SUCCESS);
  CHECK_EQ(size, buffer_bytes);

  cl_event acquired = nullptr;
  CHECK_EQ(sharing.acquire(rig.queue(), 1u, &mem, 0u, nullptr, &acquired), CL_SUCCESS);
  CHECK(acquired != nullptr);
  CHECK_EQ(::clWaitForEvents(1u, &acquired), CL_SUCCESS);
  static std::uint8_t seen[buffer_bytes];
  CHECK_EQ(::clEnqueueReadBuffer(rig.queue(), mem, CL_TRUE, 0u, sizeof seen, seen, 0u, nullptr, nullptr), CL_SUCCESS);
  CHECK(filled(seen, sizeof seen, 1u));
  fill(bytes, sizeof bytes, 2u);
  CHECK_EQ(::clEnqueueWriteBuffer(rig.queue(), mem, CL_TRUE, 0u, sizeof bytes, bytes, 0u, nullptr, nullptr), CL_SUCCESS);
  cl_event released = nullptr;
  CHECK_EQ(sharing.release(rig.queue(), 1u, &mem, 1u, &acquired, &released), CL_SUCCESS);
  CHECK(released != nullptr);
  CHECK_EQ(::clWaitForEvents(1u, &released), CL_SUCCESS);
  std::memset(seen, 0, sizeof seen);
  rig.read_buffer(name, seen, sizeof seen);
  CHECK(filled(seen, sizeof seen, 2u));

  cl_gl_object_type type = 0u;
  cl_GLuint         named = 0u;
  CHECK_EQ(sharing.object_info(mem, &type, &named), CL_SUCCESS);
  CHECK_EQ(type, static_cast<cl_gl_object_type>(CL_GL_OBJECT_BUFFER));
  CHECK_EQ(named, name);
  CHECK_EQ(sharing.object_info(mem, nullptr, nullptr), CL_SUCCESS);
  cl_GLenum target = 0u;
  CHECK_EQ(sharing.texture_info(mem, CL_GL_TEXTURE_TARGET, sizeof target, &target, nullptr), CL_INVALID_GL_OBJECT);

  ::clReleaseEvent(acquired);
  ::clReleaseEvent(released);
  sharing.forget(mem);
  CHECK_EQ(sharing.mirrors(), 0u);
  CHECK_EQ(sharing.object_info(mem, &type, &named), CL_INVALID_GL_OBJECT);
  ::clReleaseMemObject(mem);
  rig.delete_buffer(name); }

TEST(copied_gl_sharing_device, only_what_opencl_may_have_written_is_copied_back)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform platform;
  av::ClDeviceMemory memory(platform);
  GuestWaits waits(platform);
  CopiedGlSharing     sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  static std::uint8_t bytes[buffer_bytes], seen[buffer_bytes];
  fill(bytes, sizeof bytes, 3u);
  const std::uint32_t read_only = rig.buffer(bytes, sizeof bytes);
  const std::uint32_t write_only = rig.buffer(bytes, sizeof bytes);
  const std::uint32_t untaken = rig.buffer(bytes, sizeof bytes);
  cl_int              error = CL_SUCCESS;
  cl_mem const        reader = sharing.from_buffer(rig.context(), CL_MEM_READ_ONLY, read_only, &error);
  cl_mem const        writer = sharing.from_buffer(rig.context(), CL_MEM_WRITE_ONLY, write_only, &error);
  cl_mem const        idle = sharing.from_buffer(rig.context(), CL_MEM_READ_WRITE, untaken, &error);
  CHECK(reader != nullptr && writer != nullptr && idle != nullptr);
  const cl_mem both[2] = {reader, writer};
  CHECK_EQ(sharing.acquire(rig.queue(), 2u, both, 0u, nullptr, nullptr), CL_SUCCESS);
  const std::uint8_t ones[16] = {1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u};
  const cl_mem       three[3] = {reader, writer, idle};
  for (cl_mem const each : three)
      CHECK_EQ(::clEnqueueWriteBuffer(rig.queue(), each, CL_TRUE, 0u, sizeof ones, ones, 0u, nullptr, nullptr),
               CL_SUCCESS);
  CHECK_EQ(sharing.release(rig.queue(), 2u, both, 0u, nullptr, nullptr), CL_SUCCESS);
  CHECK_EQ(sharing.release(rig.queue(), 1u, &idle, 0u, nullptr, nullptr), CL_SUCCESS);
  rig.read_buffer(read_only, seen, sizeof seen);
  CHECK(filled(seen, sizeof seen, 3u));
  rig.read_buffer(untaken, seen, sizeof seen);
  CHECK(filled(seen, sizeof seen, 3u));
  rig.read_buffer(write_only, seen, sizeof seen);
  CHECK(std::memcmp(seen, ones, sizeof ones) == 0);
  bool rest_kept = true;
  for (std::size_t at = sizeof ones; at < sizeof seen; at++) rest_kept = rest_kept && seen[at] == pattern(at, 3u);
  CHECK(rest_kept);
  const std::uint8_t twos[16] = {2u, 2u, 2u, 2u, 2u, 2u, 2u, 2u, 2u, 2u, 2u, 2u, 2u, 2u, 2u, 2u};
  CHECK_EQ(::clEnqueueWriteBuffer(rig.queue(), writer, CL_TRUE, 0u, sizeof twos, twos, 0u, nullptr, nullptr),
           CL_SUCCESS);
  CHECK_EQ(sharing.release(rig.queue(), 1u, &writer, 0u, nullptr, nullptr), CL_SUCCESS);
  rig.read_buffer(write_only, seen, sizeof seen);
  CHECK(std::memcmp(seen, ones, sizeof ones) == 0);
  sharing.forget_all();
  CHECK_EQ(sharing.mirrors(), 0u);
  for (cl_mem const each : three) ::clReleaseMemObject(each);
  const std::uint32_t names[3] = {read_only, write_only, untaken};
  for (const std::uint32_t each : names) rig.delete_buffer(each); }

TEST(copied_gl_sharing_device, a_buffer_that_cannot_be_mirrored_is_refused_as_the_extension_says)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform platform;
  av::ClDeviceMemory memory(platform);
  GuestWaits waits(platform);
  CopiedGlSharing     sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  const std::uint32_t name = rig.buffer(nullptr, 64u);
  const cl_mem_flags  bad_flags[] = {0u, CL_MEM_READ_WRITE | CL_MEM_READ_ONLY, CL_MEM_USE_HOST_PTR,
                                     CL_MEM_READ_WRITE | CL_MEM_ALLOC_HOST_PTR};
  for (const cl_mem_flags flags : bad_flags) {
      cl_int error = CL_SUCCESS;
      CHECK(sharing.from_buffer(rig.context(), flags, name, &error) == nullptr);
      CHECK_EQ(error, CL_INVALID_VALUE);
  }
  cl_int error = CL_SUCCESS;
  CHECK(sharing.from_buffer(rig.context(), CL_MEM_READ_WRITE, 0u, &error) == nullptr);
  CHECK_EQ(error, CL_INVALID_GL_OBJECT);
  CHECK(sharing.from_buffer(rig.context(), CL_MEM_READ_WRITE, name + 1000u, &error) == nullptr);
  CHECK_EQ(error, CL_INVALID_GL_OBJECT);
  const std::uint32_t empty = rig.buffer(nullptr, 0u);
  CHECK(sharing.from_buffer(rig.context(), CL_MEM_READ_WRITE, empty, &error) == nullptr);
  CHECK_EQ(error, CL_INVALID_GL_OBJECT);
  CHECK(sharing.from_buffer(nullptr, CL_MEM_READ_WRITE, name, &error) == nullptr);
  CHECK_EQ(error, CL_INVALID_CONTEXT);
  CHECK(sharing.from_buffer(nullptr, CL_MEM_READ_WRITE, name, nullptr) == nullptr);
  CHECK_EQ(sharing.mirrors(), 0u);
  rig.delete_buffer(empty);
  rig.delete_buffer(name); }

TEST(copied_gl_sharing_device, a_mirror_is_claimed_from_the_card_s_budget_before_it_is_made_and_refused_past_it)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform   platform;
  av::VramLedger     ledger;
  ledger.learn(16ull << 30);
  av::ClDeviceMemory memory(platform);
  memory.bind(&ledger, nullptr);
  GuestWaits waits(platform);
  CopiedGlSharing    sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  static std::uint8_t bytes[buffer_bytes];
  const std::uint32_t buffer = rig.buffer(bytes, sizeof bytes);
  const std::uint32_t texture =
      rig.texture(gl_texture_2d, 0, gl_rgba8, gl_rgba, gl_unsigned_byte, 16u, 8u, 1u, bytes);
  cl_int       error = CL_INVALID_VALUE;
  cl_mem const mirrored = sharing.from_buffer(rig.context(), CL_MEM_READ_WRITE, buffer, &error);
  CHECK(mirrored != nullptr);
  CHECK_EQ(ledger.used(), buffer_bytes);
  cl_mem const imaged = sharing.from_texture(rig.context(), CL_MEM_READ_WRITE, gl_texture_2d, 0, texture, &error);
  CHECK(imaged != nullptr);
  CHECK_EQ(ledger.used(), buffer_bytes + 16u * 8u * 4u);
  const std::uint64_t held = ledger.used();
  CHECK(ledger.take(ledger.admissible()));
  CHECK(sharing.from_buffer(rig.context(), CL_MEM_READ_WRITE, buffer, &error) == nullptr);
  CHECK_EQ(error, CL_MEM_OBJECT_ALLOCATION_FAILURE);
  error = CL_SUCCESS;
  CHECK(sharing.from_texture(rig.context(), CL_MEM_READ_WRITE, gl_texture_2d, 0, texture, &error) == nullptr);
  CHECK_EQ(error, CL_MEM_OBJECT_ALLOCATION_FAILURE);
  CHECK_EQ(sharing.mirrors(), 2u);
  ledger.give(ledger.used() - held);
  sharing.forget_all();
  ::clReleaseMemObject(mirrored);
  CHECK_EQ(av::ClaimReturn(ledger).used_once(16u * 8u * 4u), 16u * 8u * 4u);
  ::clReleaseMemObject(imaged);
  CHECK_EQ(av::ClaimReturn(ledger).used_once(0u), 0u);
  rig.delete_texture(texture);
  rig.delete_buffer(buffer); }

TEST(copied_gl_sharing_device, the_staging_an_acquire_copies_through_is_claimed_and_refused_past_the_budget)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform   platform;
  av::VramLedger     ledger;
  ledger.learn(16ull << 30);
  av::ClDeviceMemory memory(platform);
  memory.bind(&ledger, nullptr);
  GuestWaits waits(platform);
  CopiedGlSharing    sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  static std::uint8_t bytes[buffer_bytes];
  fill(bytes, sizeof bytes, 3u);
  const std::uint32_t buffer = rig.buffer(bytes, sizeof bytes);
  cl_int       error = CL_INVALID_VALUE;
  cl_mem const mirrored = sharing.from_buffer(rig.context(), CL_MEM_READ_WRITE, buffer, &error);
  CHECK(mirrored != nullptr);
  CHECK_EQ(ledger.used(), buffer_bytes);
  const std::uint64_t room = ledger.admissible();
  CHECK(ledger.take(room - (buffer_bytes - 1u)));
  CHECK_EQ(sharing.acquire(rig.queue(), 1u, &mirrored, 0u, nullptr, nullptr), CL_MEM_OBJECT_ALLOCATION_FAILURE);
  ledger.give(room - (buffer_bytes - 1u));
  CHECK_EQ(sharing.acquire(rig.queue(), 1u, &mirrored, 0u, nullptr, nullptr), CL_SUCCESS);
  CHECK_EQ(::clFinish(rig.queue()), CL_SUCCESS);
  static std::uint8_t seen[buffer_bytes];
  CHECK_EQ(::clEnqueueReadBuffer(rig.queue(), mirrored, CL_TRUE, 0u, sizeof seen, seen, 0u, nullptr, nullptr),
           CL_SUCCESS);
  CHECK(filled(seen, sizeof seen, 3u));
  CHECK_EQ(sharing.release(rig.queue(), 1u, &mirrored, 0u, nullptr, nullptr), CL_SUCCESS);
  sharing.forget_all();
  ::clReleaseMemObject(mirrored);
  CHECK_EQ(::clFinish(rig.queue()), CL_SUCCESS);
  CHECK_EQ(av::ClaimReturn(ledger).used_once(0u), 0u);
  rig.delete_buffer(buffer); }

TEST(copied_gl_sharing_device, the_staging_image_an_acquire_copies_a_level_through_is_claimed_and_refused_past_the_budget)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform   platform;
  av::VramLedger     ledger;
  ledger.learn(16ull << 30);
  av::ClDeviceMemory memory(platform);
  memory.bind(&ledger, nullptr);
  GuestWaits waits(platform);
  CopiedGlSharing    sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  constexpr std::size_t layer_texels = 16u, layers = 3u, level_bytes = layer_texels * layers * 4u;
  static std::uint8_t   sent[level_bytes], seen[level_bytes];
  fill(sent, sizeof sent, 7u);
  const std::uint32_t texture = rig.texture(gl_texture_1d_array, 0, gl_rgba8, gl_rgba, gl_unsigned_byte,
                                            layer_texels, layers, 1u, sent);
  cl_int       error = CL_INVALID_VALUE;
  cl_mem const mirrored =
      sharing.from_texture(rig.context(), CL_MEM_READ_WRITE, gl_texture_1d_array, 0, texture, &error);
  CHECK(mirrored != nullptr);
  CHECK_EQ(ledger.used(), level_bytes);
  const std::uint64_t room = ledger.admissible();
  CHECK(ledger.take(room - (level_bytes - 1u)));
  CHECK_EQ(sharing.acquire(rig.queue(), 1u, &mirrored, 0u, nullptr, nullptr), CL_MEM_OBJECT_ALLOCATION_FAILURE);
  ledger.give(room - (level_bytes - 1u));
  CHECK_EQ(ledger.used(), level_bytes);
  CHECK_EQ(sharing.acquire(rig.queue(), 1u, &mirrored, 0u, nullptr, nullptr), CL_SUCCESS);
  CHECK_EQ(::clFinish(rig.queue()), CL_SUCCESS);
  const std::size_t origin[3] = {0u, 0u, 0u};
  const std::size_t region[3] = {layer_texels, layers, 1u};
  CHECK_EQ(::clEnqueueReadImage(rig.queue(), mirrored, CL_TRUE, origin, region, 0u, 0u, seen, 0u, nullptr, nullptr),
           CL_SUCCESS);
  CHECK(filled(seen, sizeof seen, 7u));
  CHECK_EQ(av::ClaimReturn(ledger).used_once(level_bytes), level_bytes);
  CHECK_EQ(sharing.release(rig.queue(), 1u, &mirrored, 0u, nullptr, nullptr), CL_SUCCESS);
  sharing.forget_all();
  ::clReleaseMemObject(mirrored);
  CHECK_EQ(av::ClaimReturn(ledger).used_once(0u), 0u);
  rig.delete_texture(texture); }

TEST(copied_gl_sharing_device, a_table_holds_past_its_old_bound_and_one_that_cannot_grow_refuses_the_next_mirror)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform    platform;
  av::ClDeviceMemory  memory(platform);
  GuestWaits waits(platform);
  CopiedGlSharing     sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  const std::uint32_t name = rig.buffer(nullptr, 64u);
  constexpr std::uint32_t many = 2100u;
  constexpr std::uint32_t most = 4300u;
  static cl_mem       made[most];
  bool                all_made = true;
  for (std::uint32_t index = 0u; index < many; index++) {
      made[index] = sharing.from_buffer(rig.context(), CL_MEM_READ_WRITE, name, nullptr);
      all_made = all_made && made[index] != nullptr;
  }
  CHECK(all_made);
  CHECK_EQ(sharing.mirrors(), many);
  platform.fail_allocation_at(1u);
  std::uint32_t held = many;
  cl_int        error = CL_SUCCESS;
  while (held < most && (made[held] = sharing.from_buffer(rig.context(), CL_MEM_READ_WRITE, name, &error)) != nullptr)
      held++;
  CHECK(held < most);
  CHECK_EQ(error, CL_OUT_OF_HOST_MEMORY);
  CHECK_EQ(sharing.mirrors(), held);
  platform.fail_allocation_at(0u);
  made[held] = sharing.from_buffer(rig.context(), CL_MEM_READ_WRITE, name, &error);
  CHECK(made[held] != nullptr);
  CHECK_EQ(error, CL_SUCCESS);
  held++;
  CHECK_EQ(sharing.mirrors(), held);
  sharing.forget_all();
  CHECK_EQ(sharing.mirrors(), 0u);
  for (std::uint32_t index = 0u; index < held; index++) ::clReleaseMemObject(made[index]);
  rig.delete_buffer(name); }

namespace {

constexpr std::uint32_t pool_side = 4u;
constexpr std::size_t   pool_bytes = pool_side * pool_side * 4u;

void stamp(std::uint8_t *bytes, std::uint32_t texture, std::uint8_t turn)
{
    fill(bytes, pool_bytes, turn);
    bytes[0] = static_cast<std::uint8_t>(texture);
    bytes[1] = static_cast<std::uint8_t>(texture >> 8u);
    bytes[2] = turn;
}

}

TEST(copied_gl_sharing_device, a_texture_pool_past_256_is_held_acquired_and_released_at_once)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform platform;
  av::ClDeviceMemory memory(platform);
  GuestWaits waits(platform);
  CopiedGlSharing         sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  constexpr std::uint32_t pool = 320u;
  static std::uint32_t    names[pool];
  static cl_mem           mems[pool];
  std::uint8_t            sent[pool_bytes], seen[pool_bytes];
  bool                    all_made = true;
  for (std::uint32_t at = 0u; at < pool; at++) {
      stamp(sent, at, 1u);
      names[at] = rig.texture(gl_texture_2d, 0, gl_rgba8, gl_rgba, gl_unsigned_byte, pool_side, pool_side, 1u, sent);
      cl_int error = CL_INVALID_VALUE;
      mems[at] = sharing.from_texture(rig.context(), CL_MEM_READ_WRITE, gl_texture_2d, 0, names[at], &error);
      all_made = all_made && mems[at] != nullptr && error == CL_SUCCESS;
  }
  CHECK(all_made);
  CHECK_EQ(sharing.mirrors(), pool);

  CHECK_EQ(sharing.acquire(rig.queue(), pool, mems, 0u, nullptr, nullptr), CL_SUCCESS);
  const std::size_t origin[3] = {0u, 0u, 0u};
  const std::size_t region[3] = {pool_side, pool_side, 1u};
  bool              read_own = true;
  for (std::uint32_t at = 0u; at < pool; at++) {
      stamp(sent, at, 1u);
      read_own = read_own && ::clEnqueueReadImage(rig.queue(), mems[at], CL_TRUE, origin, region, 0u, 0u, seen, 0u,
                                                  nullptr, nullptr) == CL_SUCCESS &&
                 std::memcmp(seen, sent, sizeof seen) == 0;
      stamp(sent, at, 2u);
      read_own = read_own && ::clEnqueueWriteImage(rig.queue(), mems[at], CL_TRUE, origin, region, 0u, 0u, sent, 0u,
                                                   nullptr, nullptr) == CL_SUCCESS;
  }
  CHECK(read_own);
  CHECK_EQ(sharing.release(rig.queue(), pool, mems, 0u, nullptr, nullptr), CL_SUCCESS);
  bool written_back = true, named = true;
  for (std::uint32_t at = 0u; at < pool; at++) {
      stamp(sent, at, 2u);
      std::memset(seen, 0, sizeof seen);
      rig.read_texture(gl_texture_2d, names[at], 0, gl_rgba, gl_unsigned_byte, seen);
      written_back = written_back && std::memcmp(seen, sent, sizeof seen) == 0;
      cl_GLuint name = 0u;
      named = named && sharing.object_info(mems[at], nullptr, &name) == CL_SUCCESS && name == names[at];
  }
  CHECK(written_back);
  CHECK(named);

  bool forgotten = true;
  for (std::uint32_t at = 0u; at < pool; at++) {
      sharing.forget(mems[at]);
      forgotten = forgotten && sharing.mirrors() == pool - at - 1u &&
                  sharing.object_info(mems[at], nullptr, nullptr) == CL_INVALID_GL_OBJECT;
      ::clReleaseMemObject(mems[at]);
      rig.delete_texture(names[at]);
  }
  CHECK(forgotten);
  CHECK_EQ(sharing.mirrors(), 0u); }

TEST(copied_gl_sharing_device, an_acquire_or_release_of_what_is_no_mirror_copies_nothing)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform platform;
  av::ClDeviceMemory memory(platform);
  GuestWaits waits(platform);
  CopiedGlSharing     sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  const std::uint32_t name = rig.buffer(nullptr, 64u);
  cl_mem const        mem = sharing.from_buffer(rig.context(), CL_MEM_READ_WRITE, name, nullptr);
  cl_int              error = CL_SUCCESS;
  cl_mem const        plain = ::clCreateBuffer(rig.context(), CL_MEM_READ_WRITE, 64u, nullptr, &error);
  const cl_mem        mixed[2] = {mem, plain};
  for (int pass = 0; pass < 2; pass++) {
      auto const turn = pass == 0 ? &CopiedGlSharing::acquire : &CopiedGlSharing::release;
      CHECK_EQ((sharing.*turn)(rig.queue(), 1u, nullptr, 0u, nullptr, nullptr), CL_INVALID_VALUE);
      CHECK_EQ((sharing.*turn)(rig.queue(), 0u, &mem, 0u, nullptr, nullptr), CL_INVALID_VALUE);
      CHECK_EQ((sharing.*turn)(rig.queue(), 2u, mixed, 0u, nullptr, nullptr), CL_INVALID_GL_OBJECT);
      CHECK_EQ((sharing.*turn)(rig.queue(), 1u, &mem, 1u, nullptr, nullptr), CL_INVALID_EVENT_WAIT_LIST);
      cl_event marker = nullptr;
      CHECK_EQ((sharing.*turn)(rig.queue(), 0u, nullptr, 0u, nullptr, &marker), CL_SUCCESS);
      CHECK(marker != nullptr);
      CHECK_EQ(::clWaitForEvents(1u, &marker), CL_SUCCESS);
      ::clReleaseEvent(marker);
  }
  sharing.forget_all();
  ::clReleaseMemObject(plain);
  ::clReleaseMemObject(mem);
  rig.delete_buffer(name); }

TEST(copied_gl_sharing_device, a_gl_object_gone_or_a_copy_the_host_refuses_is_answered_as_such)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform platform;
  av::ClDeviceMemory memory(platform);
  GuestWaits waits(platform);
  CopiedGlSharing     sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  const std::uint32_t kept = rig.buffer(nullptr, 64u);
  const std::uint32_t doomed = rig.buffer(nullptr, 64u);
  cl_mem const        mem = sharing.from_buffer(rig.context(), CL_MEM_READ_WRITE, kept, nullptr);
  cl_mem const        gone = sharing.from_buffer(rig.context(), CL_MEM_READ_WRITE, doomed, nullptr);
  CHECK(mem != nullptr && gone != nullptr);
  rig.delete_buffer(doomed);
  CHECK_EQ(sharing.acquire(rig.queue(), 1u, &gone, 0u, nullptr, nullptr), CL_INVALID_GL_OBJECT);

  cl_int                      error = CL_SUCCESS;
  cl_device_id const          device = static_cast<cl_device_id>(rig.device().device());
  const cl_context_properties properties[] = {
      CL_CONTEXT_PLATFORM, reinterpret_cast<cl_context_properties>(rig.device().platform()), 0};
  cl_context const       other = ::clCreateContext(properties, 1u, &device, nullptr, nullptr, &error);
  cl_command_queue const elsewhere = ::clCreateCommandQueueWithProperties(other, device, nullptr, &error);
  CHECK_EQ(sharing.acquire(elsewhere, 1u, &mem, 0u, nullptr, nullptr), CL_INVALID_CONTEXT);
  CHECK_EQ(sharing.release(elsewhere, 1u, &mem, 0u, nullptr, nullptr), CL_INVALID_CONTEXT);
  CHECK_EQ(sharing.acquire(rig.queue(), 1u, nullptr, 0u, nullptr, nullptr), CL_INVALID_VALUE);
  CHECK_EQ(sharing.acquire(nullptr, 1u, &mem, 0u, nullptr, nullptr), CL_INVALID_COMMAND_QUEUE);
  CHECK_EQ(sharing.acquire(rig.queue(), 1u, &mem, 0u, nullptr, nullptr), CL_SUCCESS);
  CHECK_EQ(sharing.release(elsewhere, 1u, &mem, 0u, nullptr, nullptr), CL_INVALID_CONTEXT);
  CHECK_EQ(sharing.acquire(rig.queue(), 1u, &mem, 0u, nullptr, nullptr), CL_SUCCESS);
  rig.delete_buffer(kept);
  CHECK_EQ(sharing.release(rig.queue(), 1u, &mem, 0u, nullptr, nullptr), CL_INVALID_GL_OBJECT);
  sharing.forget_all();
  ::clReleaseCommandQueue(elsewhere);
  ::clReleaseContext(other);
  ::clReleaseMemObject(gone);
  ::clReleaseMemObject(mem); }

namespace {

struct Level {
    std::uint32_t     target;
    std::int32_t      level;
    std::uint32_t     internal, format, type, width, height, depth, texel;
    cl_gl_object_type object;
};

void texels_of(const Level &shape, std::uint8_t *into, std::size_t bytes, std::uint8_t seed)
{
    if (shape.type != gl_float) {
        fill(into, bytes, seed);
        return;
    }
    for (std::size_t at = 0u; at < bytes / sizeof(float); at++) {
        const float value = static_cast<float>(pattern(at, seed)) * 0.5f - 7.0f;
        std::memcpy(into + at * sizeof value, &value, sizeof value);
    }
}

}

TEST(copied_gl_sharing_device, each_kind_of_texture_level_crosses_both_ways_byte_for_byte)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform platform;
  av::ClDeviceMemory memory(platform);
  GuestWaits waits(platform);
  CopiedGlSharing sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  const Level     levels[] = {
      {gl_texture_2d, 0, gl_rgba8, gl_rgba, gl_unsigned_byte, 16u, 8u, 1u, 4u, CL_GL_OBJECT_TEXTURE2D},
      {gl_texture_2d, 1, gl_rgba32f, gl_rgba, gl_float, 8u, 4u, 1u, 16u, CL_GL_OBJECT_TEXTURE2D},
      {gl_texture_rectangle, 0, gl_rgba8, gl_rgba, gl_unsigned_byte, 12u, 5u, 1u, 4u, CL_GL_OBJECT_TEXTURE2D},
      {gl_cube_negative_y, 0, gl_rgba8, gl_rgba, gl_unsigned_byte, 8u, 8u, 1u, 4u, CL_GL_OBJECT_TEXTURE2D},
      {gl_texture_1d, 0, gl_r16, gl_red, gl_unsigned_short, 32u, 1u, 1u, 2u, CL_GL_OBJECT_TEXTURE1D},
      {gl_texture_1d_array, 0, gl_rgba8, gl_rgba, gl_unsigned_byte, 16u, 3u, 1u, 4u, CL_GL_OBJECT_TEXTURE1D_ARRAY},
      {gl_texture_2d_array, 0, gl_r32ui, gl_red_integer, gl_unsigned_int, 8u, 4u, 3u, 4u,
       CL_GL_OBJECT_TEXTURE2D_ARRAY},
      {gl_texture_3d, 0, gl_rg8, gl_rg, gl_unsigned_byte, 8u, 4u, 2u, 2u, CL_GL_OBJECT_TEXTURE3D},
  };
  static std::uint8_t sent[16384], seen[16384], back[16384];
  for (const Level &shape : levels) {
      const std::size_t bytes = std::size_t{shape.width} * shape.height * shape.depth * shape.texel;
      texels_of(shape, sent, bytes, 5u);
      const std::uint32_t name = rig.texture(shape.target, shape.level, shape.internal, shape.format, shape.type,
                                             shape.width, shape.height, shape.depth, sent);
      cl_int       error = CL_INVALID_VALUE;
      cl_mem const mem = sharing.from_texture(rig.context(), CL_MEM_READ_WRITE, shape.target, shape.level, name, &error);
      if (mem == nullptr) {
          std::fprintf(stderr, "target %x internal %x: %d\n", shape.target, shape.internal, error);
          CHECK(mem != nullptr);
          continue;
      }
      CHECK_EQ(error, CL_SUCCESS);
      CHECK_EQ(sharing.acquire(rig.queue(), 1u, &mem, 0u, nullptr, nullptr), CL_SUCCESS);
      const std::size_t origin[3] = {0u, 0u, 0u};
      const std::size_t region[3] = {shape.width, shape.height, shape.depth};
      std::memset(seen, 0, bytes);
      CHECK_EQ(::clEnqueueReadImage(rig.queue(), mem, CL_TRUE, origin, region, 0u, 0u, seen, 0u, nullptr, nullptr),
               CL_SUCCESS);
      CHECK(std::memcmp(seen, sent, bytes) == 0);
      texels_of(shape, sent, bytes, 9u);
      CHECK_EQ(::clEnqueueWriteImage(rig.queue(), mem, CL_TRUE, origin, region, 0u, 0u, sent, 0u, nullptr, nullptr),
               CL_SUCCESS);
      CHECK_EQ(sharing.release(rig.queue(), 1u, &mem, 0u, nullptr, nullptr), CL_SUCCESS);
      std::memset(back, 0, bytes);
      rig.read_texture(shape.target, name, shape.level, shape.format, shape.type, back);
      CHECK(std::memcmp(back, sent, bytes) == 0);

      cl_gl_object_type type = 0u;
      cl_GLuint         named = 0u;
      CHECK_EQ(sharing.object_info(mem, &type, &named), CL_SUCCESS);
      CHECK_EQ(type, shape.object);
      CHECK_EQ(named, name);
      cl_GLenum   target = 0u;
      cl_GLint    level = -1;
      std::size_t answered = 0u;
      CHECK_EQ(sharing.texture_info(mem, CL_GL_TEXTURE_TARGET, sizeof target, &target, &answered), CL_SUCCESS);
      CHECK_EQ(target, shape.target);
      CHECK_EQ(answered, sizeof target);
      CHECK_EQ(sharing.texture_info(mem, CL_GL_MIPMAP_LEVEL, sizeof level, &level, nullptr), CL_SUCCESS);
      CHECK_EQ(level, shape.level);
      sharing.forget(mem);
      ::clReleaseMemObject(mem);
      rig.delete_texture(name);
  }
  CHECK_EQ(sharing.mirrors(), 0u); }

TEST(copied_gl_sharing_device, a_level_redefined_larger_after_it_was_mirrored_is_refused_at_the_acquire)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform platform;
  av::ClDeviceMemory memory(platform);
  GuestWaits waits(platform);
  CopiedGlSharing  sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  constexpr std::uint32_t mirrored = 2u, redefined = 2048u;
  static std::uint8_t sent[mirrored * mirrored * 4u], larger[redefined * redefined * 4u], seen[sizeof sent];
  fill(sent, sizeof sent, 3u);
  const std::uint32_t name =
      rig.texture(gl_texture_2d, 0, gl_rgba8, gl_rgba, gl_unsigned_byte, mirrored, mirrored, 1u, sent);
  cl_int       error = CL_INVALID_VALUE;
  cl_mem const mem = sharing.from_texture(rig.context(), CL_MEM_READ_WRITE, gl_texture_2d, 0, name, &error);
  CHECK(mem != nullptr);
  if (mem == nullptr) return;
  CHECK(rig.gl().make_current());
  auto const bind = reinterpret_cast<void (*)(std::uint32_t, std::uint32_t)>(rig.gl().resolve("glBindTexture"));
  auto const image = reinterpret_cast<void (*)(std::uint32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t,
                                               std::int32_t, std::uint32_t, std::uint32_t, const void *)>(
      rig.gl().resolve("glTexImage2D"));
  const auto define = [&](std::uint32_t side, const void *texels) {
      CHECK(rig.gl().make_current());
      bind(gl_texture_2d, name);
      image(gl_texture_2d, 0, static_cast<std::int32_t>(gl_rgba8), static_cast<std::int32_t>(side),
            static_cast<std::int32_t>(side), 0, gl_rgba, gl_unsigned_byte, texels);
      bind(gl_texture_2d, 0u);
      rig.finish();
  };
  fill(larger, sizeof larger, 11u);
  define(redefined, larger);
  CHECK_EQ(sharing.acquire(rig.queue(), 1u, &mem, 0u, nullptr, nullptr), CL_INVALID_GL_OBJECT);

  define(mirrored, sent);
  CHECK_EQ(sharing.acquire(rig.queue(), 1u, &mem, 0u, nullptr, nullptr), CL_SUCCESS);
  const std::size_t origin[3] = {0u, 0u, 0u};
  const std::size_t region[3] = {mirrored, mirrored, 1u};
  CHECK_EQ(::clEnqueueReadImage(rig.queue(), mem, CL_TRUE, origin, region, 0u, 0u, seen, 0u, nullptr, nullptr),
           CL_SUCCESS);
  CHECK(std::memcmp(seen, sent, sizeof sent) == 0);
  CHECK_EQ(sharing.release(rig.queue(), 1u, &mem, 0u, nullptr, nullptr), CL_SUCCESS);
  sharing.forget(mem);
  ::clReleaseMemObject(mem);
  rig.delete_texture(name); }

TEST(copied_gl_sharing_device, a_texture_question_is_answered_as_clGetGLTextureInfo_answers)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform platform;
  av::ClDeviceMemory memory(platform);
  GuestWaits waits(platform);
  CopiedGlSharing     sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  const std::uint32_t name = rig.texture(gl_texture_2d, 0, gl_rgba8, gl_rgba, gl_unsigned_byte, 4u, 4u, 1u, nullptr);
  cl_mem const        mem = sharing.from_texture(rig.context(), CL_MEM_READ_ONLY, gl_texture_2d, 0, name, nullptr);
  CHECK(mem != nullptr);
  std::size_t answered = 0u;
  CHECK_EQ(sharing.texture_info(mem, CL_GL_MIPMAP_LEVEL, 0u, nullptr, &answered), CL_SUCCESS);
  CHECK_EQ(answered, sizeof(cl_GLint));
  CHECK_EQ(sharing.texture_info(mem, CL_GL_TEXTURE_TARGET, 0u, nullptr, nullptr), CL_SUCCESS);
  std::uint8_t cramped = 0xEEu;
  CHECK_EQ(sharing.texture_info(mem, CL_GL_TEXTURE_TARGET, sizeof cramped, &cramped, nullptr), CL_INVALID_VALUE);
  CHECK_EQ(cramped, 0xEEu);
  std::int32_t samples = 0;
  CHECK_EQ(sharing.texture_info(mem, CL_GL_NUM_SAMPLES, sizeof samples, &samples, nullptr), CL_INVALID_VALUE);
  int nothing = 0;
  CHECK_EQ(sharing.texture_info(reinterpret_cast<cl_mem>(&nothing), CL_GL_TEXTURE_TARGET, 0u, nullptr, nullptr),
           CL_INVALID_GL_OBJECT);
  sharing.forget(mem);
  ::clReleaseMemObject(mem);
  rig.delete_texture(name); }

TEST(copied_gl_sharing_device, a_texture_that_cannot_be_mirrored_is_refused_as_the_extension_says)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform platform;
  av::ClDeviceMemory memory(platform);
  GuestWaits waits(platform);
  CopiedGlSharing     sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  const std::uint32_t name = rig.texture(gl_texture_2d, 0, gl_rgba8, gl_rgba, gl_unsigned_byte, 4u, 4u, 1u, nullptr);
  const std::uint32_t rgb = rig.texture(gl_texture_2d, 0, gl_rgb8, gl_rgb, gl_unsigned_byte, 4u, 4u, 1u, nullptr);
  struct Case {
      cl_mem_flags  flags;
      std::uint32_t target;
      std::int32_t  level;
      std::uint32_t texture;
      cl_int        refusal;
  };
  const Case cases[] = {
      {CL_MEM_READ_WRITE, 0x8C2Au , 0, name, CL_INVALID_VALUE},
      {CL_MEM_READ_WRITE, 0x9100u , 0, name, CL_INVALID_VALUE},
      {CL_MEM_READ_WRITE, gl_texture_2d, -1, name, CL_INVALID_MIP_LEVEL},
      {CL_MEM_READ_WRITE | CL_MEM_COPY_HOST_PTR, gl_texture_2d, 0, name, CL_INVALID_VALUE},
      {CL_MEM_READ_WRITE, gl_texture_3d, 0, name, CL_INVALID_GL_OBJECT},
      {CL_MEM_READ_WRITE, gl_texture_2d, 0, 0u, CL_INVALID_GL_OBJECT},
      {CL_MEM_READ_WRITE, gl_texture_2d, 0, name + 1000u, CL_INVALID_GL_OBJECT},
      {CL_MEM_READ_WRITE, gl_texture_2d, 3, name, CL_INVALID_GL_OBJECT},
      {CL_MEM_READ_WRITE, gl_texture_2d, 0, rgb, CL_INVALID_IMAGE_FORMAT_DESCRIPTOR},
  };
  for (const Case &item : cases) {
      cl_int error = CL_SUCCESS;
      CHECK(sharing.from_texture(rig.context(), item.flags, item.target, item.level, item.texture, &error) == nullptr);
      CHECK_EQ(error, item.refusal);
      CHECK(sharing.from_texture(rig.context(), item.flags, item.target, item.level, item.texture, nullptr) ==
            nullptr);
  }
  cl_int error = CL_SUCCESS;
  CHECK(sharing.from_texture(nullptr, CL_MEM_READ_WRITE, gl_texture_2d, 0, name, &error) == nullptr);
  CHECK_EQ(error, CL_INVALID_CONTEXT);
  CHECK_EQ(sharing.mirrors(), 0u);
  rig.delete_texture(rgb);
  rig.delete_texture(name); }

TEST(copied_gl_sharing_device, a_renderbuffer_crosses_through_a_texture_of_its_storage)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform platform;
  av::ClDeviceMemory memory(platform);
  GuestWaits waits(platform);
  CopiedGlSharing     sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  const float         red[4] = {0.8f, 0.1f, 0.3f, 1.0f};
  const std::uint32_t renderbuffer = rig.renderbuffer(gl_rgba8, 16u, 16u, red);
  cl_int              error = CL_INVALID_VALUE;
  cl_mem const        mem = sharing.from_renderbuffer(rig.context(), CL_MEM_READ_WRITE, renderbuffer, &error);
  if (mem == nullptr) {
      std::fprintf(stderr, "this host makes no texture of a renderbuffer (%d)\n", error);
      rig.delete_renderbuffer(renderbuffer);
      return;
  }
  CHECK_EQ(error, CL_SUCCESS);
  CHECK_EQ(sharing.acquire(rig.queue(), 1u, &mem, 0u, nullptr, nullptr), CL_SUCCESS);
  const std::size_t at[3] = {5u, 7u, 0u}, one[3] = {1u, 1u, 1u};
  std::uint8_t      pixel[4] = {};
  CHECK_EQ(::clEnqueueReadImage(rig.queue(), mem, CL_TRUE, at, one, 0u, 0u, pixel, 0u, nullptr, nullptr), CL_SUCCESS);
  CHECK(pixel[0] >= 203u && pixel[0] <= 205u);
  CHECK(pixel[1] >= 25u && pixel[1] <= 27u);
  CHECK(pixel[2] >= 76u && pixel[2] <= 78u);
  CHECK_EQ(pixel[3], 255u);
  const std::uint8_t green[4] = {10u, 230u, 40u, 255u};
  CHECK_EQ(::clEnqueueWriteImage(rig.queue(), mem, CL_TRUE, at, one, 0u, 0u, green, 0u, nullptr, nullptr), CL_SUCCESS);
  CHECK_EQ(sharing.release(rig.queue(), 1u, &mem, 0u, nullptr, nullptr), CL_SUCCESS);
  static std::uint8_t pixels[16u * 16u * 4u];
  rig.read_renderbuffer(renderbuffer, 16u, 16u, pixels);
  CHECK(std::memcmp(&pixels[(7u * 16u + 5u) * 4u], green, sizeof green) == 0);
  CHECK(pixels[(7u * 16u + 6u) * 4u] >= 203u);

  cl_gl_object_type type = 0u;
  cl_GLuint         named = 0u;
  CHECK_EQ(sharing.object_info(mem, &type, &named), CL_SUCCESS);
  CHECK_EQ(type, static_cast<cl_gl_object_type>(CL_GL_OBJECT_RENDERBUFFER));
  CHECK_EQ(named, renderbuffer);
  cl_GLenum target = 0u;
  CHECK_EQ(sharing.texture_info(mem, CL_GL_TEXTURE_TARGET, sizeof target, &target, nullptr), CL_INVALID_GL_OBJECT);
  sharing.forget(mem);
  CHECK_EQ(sharing.mirrors(), 0u);
  ::clReleaseMemObject(mem);

  cl_mem const held = sharing.from_renderbuffer(rig.context(), CL_MEM_READ_ONLY, renderbuffer, nullptr);
  CHECK(held != nullptr);
  sharing.forget_all();
  CHECK_EQ(sharing.mirrors(), 0u);
  ::clReleaseMemObject(held);
  rig.delete_renderbuffer(renderbuffer); }

TEST(copied_gl_sharing_device, a_renderbuffer_that_cannot_be_mirrored_is_refused)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform platform;
  av::ClDeviceMemory memory(platform);
  GuestWaits waits(platform);
  CopiedGlSharing     sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  const float         grey[4] = {0.5f, 0.5f, 0.5f, 1.0f};
  const std::uint32_t rgba = rig.renderbuffer(gl_rgba8, 4u, 4u, grey);
  const std::uint32_t rgb = rig.renderbuffer(gl_rgb8, 4u, 4u, grey);
  cl_int              error = CL_SUCCESS;
  CHECK(sharing.from_renderbuffer(rig.context(), CL_MEM_READ_WRITE, rgba + 1000u, &error) == nullptr);
  CHECK_EQ(error, CL_INVALID_GL_OBJECT);
  CHECK(sharing.from_renderbuffer(rig.context(), CL_MEM_READ_WRITE, rgba + 1000u, nullptr) == nullptr);
  CHECK(sharing.from_renderbuffer(rig.context(), CL_MEM_READ_WRITE, rgb, &error) == nullptr);
  CHECK_EQ(error, CL_INVALID_IMAGE_FORMAT_DESCRIPTOR);
  CHECK(sharing.from_renderbuffer(rig.context(), 0u, rgba, &error) == nullptr);
  CHECK_EQ(error, CL_INVALID_VALUE);
  CHECK_EQ(sharing.mirrors(), 0u);
  rig.delete_renderbuffer(rgb);
  rig.delete_renderbuffer(rgba); }

TEST(copied_gl_sharing_device, the_guest_s_context_is_made_as_it_asked)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform platform;
  av::ClDeviceMemory memory(platform);
  GuestWaits waits(platform);
  CopiedGlSharing             sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  cl_device_id const          device = static_cast<cl_device_id>(rig.device().device());
  const cl_context_properties properties[] = {
      CL_CONTEXT_PLATFORM, reinterpret_cast<cl_context_properties>(rig.device().platform()), 0};
  cl_int           error = CL_INVALID_VALUE;
  av::GlSharing   &chosen = sharing;
  cl_context const made = chosen.make_context(properties, 1u, &device, &error);
  CHECK(made != nullptr);
  CHECK_EQ(error, CL_SUCCESS);
  cl_context_properties named[8] = {};
  std::size_t           bytes = 0u;
  CHECK_EQ(::clGetContextInfo(made, CL_CONTEXT_PROPERTIES, sizeof named, named, &bytes), CL_SUCCESS);
  CHECK_EQ(bytes, sizeof properties);
  ::clReleaseContext(made); }

TEST(copied_gl_sharing_device, an_acquire_behind_a_user_event_the_guest_sets_later_returns_at_once_and_copies_once_it_is_set)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform platform;
  av::ClDeviceMemory memory(platform);
  GuestWaits waits(platform);
  CopiedGlSharing sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  static std::uint8_t bytes[buffer_bytes];
  fill(bytes, sizeof bytes, 5u);
  const std::uint32_t name = rig.buffer(bytes, sizeof bytes);
  cl_mem const        mem = sharing.from_buffer(rig.context(), CL_MEM_READ_WRITE, name, nullptr);
  CHECK(mem != nullptr);
  cl_int         error = CL_INVALID_VALUE;
  cl_event const gate = ::clCreateUserEvent(rig.context(), &error);
  CHECK_EQ(error, CL_SUCCESS);
  waits.gates.track(gate);
  const std::uint64_t began = waits.clock.now_nanoseconds();
  CHECK_EQ(sharing.acquire(rig.queue(), 1u, &mem, 1u, &gate, nullptr), CL_SUCCESS);
  CHECK(waits.clock.now_nanoseconds() - began < av::GpuWorkWindow::wait_nanoseconds);
  CHECK_EQ(::clSetUserEventStatus(gate, CL_COMPLETE), CL_SUCCESS);
  waits.gates.settled(gate);
  static std::uint8_t seen[buffer_bytes];
  CHECK_EQ(::clEnqueueReadBuffer(rig.queue(), mem, CL_TRUE, 0u, sizeof seen, seen, 0u, nullptr, nullptr), CL_SUCCESS);
  CHECK(filled(seen, sizeof seen, 5u));
  CHECK_EQ(sharing.release(rig.queue(), 1u, &mem, 0u, nullptr, nullptr), CL_SUCCESS);
  ::clReleaseEvent(gate);
  sharing.forget_all();
  ::clReleaseMemObject(mem);
  rig.delete_buffer(name); }

TEST(copied_gl_sharing_device, a_release_behind_a_user_event_the_guest_has_not_set_is_refused_after_a_window_not_waited_on)
{ HostGlRig rig;
  Vehicle   vehicle(rig);
  if (!rig.ready() || !vehicle.ready()) return;
  av::MockPlatform platform;
  av::ClDeviceMemory memory(platform);
  GuestWaits waits(platform);
  CopiedGlSharing sharing(platform, vehicle.objects(), vehicle.textures(), memory, waits.guest);
  static std::uint8_t bytes[buffer_bytes];
  fill(bytes, sizeof bytes, 6u);
  const std::uint32_t name = rig.buffer(bytes, sizeof bytes);
  cl_mem const        mem = sharing.from_buffer(rig.context(), CL_MEM_READ_WRITE, name, nullptr);
  CHECK(mem != nullptr);
  CHECK_EQ(sharing.acquire(rig.queue(), 1u, &mem, 0u, nullptr, nullptr), CL_SUCCESS);
  fill(bytes, sizeof bytes, 7u);
  CHECK_EQ(::clEnqueueWriteBuffer(rig.queue(), mem, CL_TRUE, 0u, sizeof bytes, bytes, 0u, nullptr, nullptr), CL_SUCCESS);
  cl_int         error = CL_INVALID_VALUE;
  cl_event const gate = ::clCreateUserEvent(rig.context(), &error);
  waits.gates.track(gate);
  const std::uint64_t began = waits.clock.now_nanoseconds();
  CHECK_EQ(sharing.release(rig.queue(), 1u, &mem, 1u, &gate, nullptr), CL_OUT_OF_RESOURCES);
  const std::uint64_t spent = waits.clock.now_nanoseconds() - began;
  CHECK(spent >= av::GpuWorkWindow::wait_nanoseconds);
  CHECK(spent < 2u * av::GpuWorkWindow::wait_nanoseconds);
  CHECK_EQ(::clSetUserEventStatus(gate, CL_COMPLETE), CL_SUCCESS);
  waits.gates.settled(gate);
  CHECK_EQ(sharing.release(rig.queue(), 1u, &mem, 1u, &gate, nullptr), CL_SUCCESS);
  static std::uint8_t back[buffer_bytes];
  rig.read_buffer(name, back, sizeof back);
  CHECK(filled(back, sizeof back, 7u));
  ::clReleaseEvent(gate);
  sharing.forget_all();
  ::clReleaseMemObject(mem);
  rig.delete_buffer(name); }
