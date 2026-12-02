#include "core/support/file_identity.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

FileIdentity::FileIdentity() : device_(0u), inode_(0u), known_(false)
{
    AV_SCOPE("FileIdentity::FileIdentity");
}

FileIdentity::FileIdentity(uint64_t device, uint64_t inode) : device_(device), inode_(inode), known_(true)
{
    AV_SCOPE("FileIdentity::FileIdentity");
}

bool FileIdentity::known() const
{
    AV_SCOPE("FileIdentity::known");
    return known_;
}

bool FileIdentity::same(const FileIdentity &other) const
{
    AV_SCOPE("FileIdentity::same");
    return known_ && other.known_ && device_ == other.device_ && inode_ == other.inode_;
}

}
