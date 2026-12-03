#ifndef AV_FILE_IDENTITY_HPP
#define AV_FILE_IDENTITY_HPP

#include <stdint.h>

namespace av {

class FileIdentity {
public:
    FileIdentity();
    FileIdentity(uint64_t device, uint64_t inode);

    bool known() const;
    bool same(const FileIdentity &other) const;

private:
    uint64_t device_;
    uint64_t inode_;
    bool     known_;
};

}

#endif
