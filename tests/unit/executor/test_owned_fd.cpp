#include "executor/owned_fd.hpp"
#include "harness/framework/test_registry.hpp"

#include <fcntl.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <unistd.h>

using av::OwnedFd;

namespace {

bool open_descriptor(int fd) { return fd >= 0 && fcntl(fd, F_GETFD) != -1; }

}

TEST(owned_fd, closes_the_descriptor_it_holds_when_it_goes)
{ int fd = eventfd(0u, EFD_CLOEXEC);
  CHECK(fd >= 0);
  {
      OwnedFd owner(fd);
      CHECK(owner.held());
      CHECK_EQ(owner.fd(), fd);
      CHECK(open_descriptor(fd));
  }
  CHECK(!open_descriptor(fd)); }

TEST(owned_fd, holds_nothing_until_given_a_descriptor_and_lets_go_when_taken)
{ OwnedFd owner;
  CHECK(!owner.held());
  CHECK_EQ(owner.fd(), -1);
  const int fd = eventfd(0u, EFD_CLOEXEC);
  owner.hold(fd);
  CHECK(owner.held());
  CHECK_EQ(owner.take(), fd);
  CHECK(!owner.held());
  CHECK(open_descriptor(fd));
  owner.hold(fd);
  owner.close();
  CHECK(!owner.held());
  CHECK(!open_descriptor(fd)); }

TEST(owned_fd_hold_copy, holds_a_duplicate_and_leaves_the_original_to_its_owner)
{ const int fd = eventfd(0u, EFD_CLOEXEC);
  OwnedFd   copy;
  CHECK(copy.hold_copy(fd));
  CHECK(copy.held());
  CHECK(copy.fd() != fd);
  CHECK(open_descriptor(copy.fd()));
  CHECK((fcntl(copy.fd(), F_GETFD) & FD_CLOEXEC) != 0);
  close(fd);
  CHECK(open_descriptor(copy.fd()));
  const int first = copy.fd();
  CHECK(!copy.hold_copy(-1));
  CHECK(!copy.held());
  CHECK(!open_descriptor(first)); }

TEST(owned_fd_copy_to, duplicates_into_another_owner_and_a_held_nothing_copies_nothing)
{ OwnedFd original(eventfd(0u, EFD_CLOEXEC));
  OwnedFd other;
  CHECK(original.copy_to(other));
  CHECK(other.held());
  CHECK(other.fd() != original.fd());
  const int kept = other.fd();
  OwnedFd empty;
  CHECK(!empty.copy_to(other));
  CHECK(!other.held());
  CHECK(!open_descriptor(kept));
  CHECK(original.held()); }

TEST(owned_fd_extent, is_the_size_the_descriptor_ends_at_and_leaves_its_position_at_the_start)
{ const int fd = memfd_create("extent", 0);
  CHECK(fd >= 0);
  CHECK_EQ(ftruncate(fd, 12345), 0);
  CHECK_EQ(lseek(fd, 100, SEEK_SET), 100);
  OwnedFd owner(fd);
  CHECK_EQ(owner.extent(), 12345u);
  CHECK_EQ(lseek(fd, 0, SEEK_CUR), 0); }

TEST(owned_fd_extent, is_nothing_for_an_empty_file_or_no_descriptor)
{ OwnedFd none;
  CHECK_EQ(none.extent(), 0u);
  OwnedFd empty(memfd_create("empty", 0));
  CHECK_EQ(empty.extent(), 0u); }

TEST(owned_fd_payload, is_the_whole_descriptor_whatever_the_sender_claims)
{ const int fd = memfd_create("payload", 0);
  CHECK(fd >= 0);
  CHECK_EQ(ftruncate(fd, 3145728), 0);
  OwnedFd owner(fd);
  CHECK_EQ(owner.payload(2899968u), 3145728u);
  CHECK_EQ(owner.payload(4194304u), 3145728u);
  CHECK_EQ(owner.payload(0u), 3145728u); }

TEST(owned_fd_payload, is_the_claim_where_the_descriptor_has_no_extent)
{ OwnedFd none;
  CHECK_EQ(none.payload(4096u), 4096u);
  OwnedFd empty(memfd_create("empty", 0));
  CHECK_EQ(empty.payload(8192u), 8192u); }

TEST(owned_fd_identity, names_one_open_file_and_an_unknown_identity_matches_nothing)
{ const int first = memfd_create("identity-a", MFD_CLOEXEC);
  const int second = memfd_create("identity-b", MFD_CLOEXEC);
  CHECK(first >= 0 && second >= 0);
  OwnedFd one(first);
  OwnedFd two(second);
  const av::OwnedFdIdentity a = one.identity();
  CHECK(a.known());
  CHECK(a.same(one.identity()));
  CHECK(!a.same(two.identity()));
  OwnedFd copy;
  CHECK(one.copy_to(copy));
  CHECK(a.same(copy.identity()));
  const av::OwnedFdIdentity unknown;
  CHECK(!unknown.known());
  CHECK(!unknown.same(unknown));
  CHECK(!unknown.same(a));
  CHECK(!a.same(unknown));
  CHECK(!OwnedFd().identity().known());
  CHECK(av::OwnedFdIdentity(1u, 2u).same(av::OwnedFdIdentity(1u, 2u)));
  CHECK(!av::OwnedFdIdentity(1u, 2u).same(av::OwnedFdIdentity(1u, 3u)));
  CHECK(!av::OwnedFdIdentity(1u, 2u).same(av::OwnedFdIdentity(4u, 2u))); }

TEST(owned_fd_settle_failed_import, a_descriptor_the_failed_import_still_left_open_stays_held_and_is_closed_by_its_owner)
{ const int fd = memfd_create("kept", MFD_CLOEXEC);
  CHECK(fd >= 0);
  {
      OwnedFd held(fd);
      const av::OwnedFdIdentity before = held.identity();
      held.settle_failed_import(before);
      CHECK(held.held());
      CHECK_EQ(held.fd(), fd);
  }
  CHECK(!open_descriptor(fd)); }

TEST(owned_fd_settle_failed_import, a_descriptor_the_failed_import_consumed_is_let_go_without_closing_the_file_now_at_that_number)
{ const int fd = memfd_create("consumed", MFD_CLOEXEC);
  CHECK(fd >= 0);
  int reused = -1;
  {
      OwnedFd held(fd);
      const av::OwnedFdIdentity before = held.identity();
      ::close(fd);
      reused = memfd_create("reused", MFD_CLOEXEC);
      CHECK_EQ(reused, fd);
      held.settle_failed_import(before);
      CHECK(!held.held());
  }
  CHECK(open_descriptor(reused));
  ::close(reused); }

TEST(owned_fd_settle_failed_import, a_descriptor_closed_and_not_reused_is_let_go)
{ const int fd = memfd_create("gone", MFD_CLOEXEC);
  CHECK(fd >= 0);
  OwnedFd held(fd);
  const av::OwnedFdIdentity before = held.identity();
  ::close(fd);
  held.settle_failed_import(before);
  CHECK(!held.held()); }

TEST(owned_fd_settle_failed_import, without_a_known_identity_or_a_descriptor_nothing_changes)
{ const int fd = memfd_create("unknown", MFD_CLOEXEC);
  CHECK(fd >= 0);
  OwnedFd held(fd);
  held.settle_failed_import(av::OwnedFdIdentity());
  CHECK(held.held());
  OwnedFd empty;
  empty.settle_failed_import(av::OwnedFdIdentity(1u, 2u));
  CHECK(!empty.held()); }
