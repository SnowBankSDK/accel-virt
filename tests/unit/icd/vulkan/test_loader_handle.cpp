#include "harness/framework/test_registry.hpp"
#include "icd/vulkan/loader_handle.hpp"

#include <cstdint>

using av::icd::LoaderHandle;

namespace {

constexpr std::uint64_t queue_host = 0x6600u;

}

TEST(loader_handle, a_queue_has_no_idle_fence_until_one_is_kept)
{ LoaderHandle queue(LoaderHandle::Kind::queue, queue_host, nullptr, nullptr);
  CHECK_EQ(queue.idle_fence(), 0u);
  queue.keep_idle_fence(0x8800u);
  CHECK_EQ(queue.idle_fence(), 0x8800u);
  queue.keep_idle_fence(0u);
  CHECK_EQ(queue.idle_fence(), 0u); }

TEST(loader_handle, a_queue_was_never_idle_until_marked_and_then_at_that_count)
{ LoaderHandle queue(LoaderHandle::Kind::queue, queue_host, nullptr, nullptr);
  CHECK(queue.idle_at() == ~std::uint64_t{0});
  CHECK(queue.idle_at() != 0u);
  queue.mark_idle(0u);
  CHECK_EQ(queue.idle_at(), 0u);
  queue.mark_idle(41u);
  CHECK_EQ(queue.idle_at(), 41u);
  CHECK_EQ(queue.idle_fence(), 0u);
  queue.keep_idle_fence(0x8801u);
  CHECK_EQ(queue.idle_at(), 41u); }

TEST(loader_handle, a_command_buffer_keeps_the_pool_it_came_from_and_nothing_else_may_have_one)
{ int token = 0;
  av::icd::Connection *const connection = reinterpret_cast<av::icd::Connection *>(&token);
  LoaderHandle instance(LoaderHandle::Kind::instance, 0x1100u, connection, nullptr);
  LoaderHandle command_buffer(LoaderHandle::Kind::command_buffer, 0x5500u, connection, &instance);
  CHECK_EQ(command_buffer.pool(), 0u);
  command_buffer.allocated_from_pool(0x9900u);
  CHECK_EQ(command_buffer.pool(), 0x9900u);
  CHECK(command_buffer.invariants_hold());
  LoaderHandle queue(LoaderHandle::Kind::queue, queue_host, connection, &instance);
  CHECK(queue.invariants_hold());
  queue.allocated_from_pool(0x9900u);
  CHECK(!queue.invariants_hold()); }

TEST(loader_handle, only_a_command_buffer_may_be_secondary_and_none_is_until_told)
{ int token = 0;
  av::icd::Connection *const connection = reinterpret_cast<av::icd::Connection *>(&token);
  LoaderHandle instance(LoaderHandle::Kind::instance, 0x1100u, connection, nullptr);
  LoaderHandle command_buffer(LoaderHandle::Kind::command_buffer, 0x5500u, connection, &instance);
  CHECK(!command_buffer.secondary());
  command_buffer.allocated_as_secondary();
  CHECK(command_buffer.secondary());
  CHECK(command_buffer.invariants_hold());
  LoaderHandle queue(LoaderHandle::Kind::queue, queue_host, connection, &instance);
  queue.allocated_as_secondary();
  CHECK(!queue.invariants_hold()); }
