#include "core/support/file_identity.hpp"
#include "harness/framework/test_registry.hpp"

using av::FileIdentity;

TEST(file_identity, is_the_same_only_for_the_same_device_and_inode)
{ CHECK(FileIdentity(1u, 2u).known());
  CHECK(FileIdentity(1u, 2u).same(FileIdentity(1u, 2u)));
  CHECK(!FileIdentity(1u, 2u).same(FileIdentity(1u, 3u)));
  CHECK(!FileIdentity(1u, 2u).same(FileIdentity(4u, 2u))); }

TEST(file_identity, an_unknown_identity_matches_nothing_not_even_itself)
{ const FileIdentity unknown;
  CHECK(!unknown.known());
  CHECK(!unknown.same(unknown));
  CHECK(!unknown.same(FileIdentity(0u, 0u)));
  CHECK(!FileIdentity(0u, 0u).same(unknown)); }
