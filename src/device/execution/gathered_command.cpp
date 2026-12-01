#include "device/execution/gathered_command.hpp"

#include "core/trace/function_scope.hpp"
#include "device/host/host.hpp"
#include "proto/submission/command_pieces.hpp"

namespace av {

namespace {
constexpr size_t least_block = size_t{1} << 20;
constexpr size_t most_block = CommandPieces::most_gathered;
static_assert(most_block % least_block == 0u && ((most_block / least_block) & (most_block / least_block - 1u)) == 0u,
              "doubling from the least block must land on the most one");

}

GatheredCommand::GatheredCommand(Host &host) : host_(host), block_(nullptr), capacity_(0u), used_(0u)
{
    AV_SCOPE("GatheredCommand::GatheredCommand");
}

GatheredCommand::~GatheredCommand()
{
    AV_SCOPE("GatheredCommand::~GatheredCommand");
    clear();
}

Status GatheredCommand::gather(const uint8_t *body, size_t length)
{
    AV_SCOPE("GatheredCommand::gather");
    return append(body, length);
}

bool GatheredCommand::gathering() const
{
    AV_SCOPE("GatheredCommand::gathering");
    return used_ != 0u;
}

Status GatheredCommand::close(const uint8_t *body, size_t length, const uint8_t *&payload, size_t &size)
{
    AV_SCOPE("GatheredCommand::close");
    payload = nullptr;
    size = 0u;
    const Status appended = append(body, length);
    if (appended != Status::ok) return appended;
    payload = block_;
    size = used_;
    return Status::ok;
}

Status GatheredCommand::append(const uint8_t *body, size_t length)
{
    AV_SCOPE("GatheredCommand::append");
    if (length == 0u) return Status::ok;
    if (length > most_block - used_) {
        clear();
        return Status::too_large;
    }
    if (used_ + length > capacity_) {
        size_t bytes = capacity_ > least_block ? capacity_ : least_block;
        while (bytes < used_ + length) bytes *= 2u;
        auto *const grown = static_cast<uint8_t *>(host_.allocate(bytes, Pool::paged));
        if (grown == nullptr) {
            clear();
            return Status::no_memory;
        }
        if (used_ != 0u) __builtin_memcpy(grown, block_, used_);
        if (block_ != nullptr) host_.release(block_);
        block_ = grown;
        capacity_ = bytes;
    }
    __builtin_memcpy(block_ + used_, body, length);
    used_ += length;
    return Status::ok;
}

void GatheredCommand::finish()
{
    AV_SCOPE("GatheredCommand::finish");
    used_ = 0u;
}

void GatheredCommand::clear()
{
    AV_SCOPE("GatheredCommand::clear");
    if (block_ != nullptr) host_.release(block_);
    block_ = nullptr;
    capacity_ = 0u;
    used_ = 0u;
}

bool GatheredCommand::invariants_hold() const
{
    AV_SCOPE("GatheredCommand::invariants_hold");
    return used_ <= capacity_ && capacity_ <= most_block && (block_ == nullptr) == (capacity_ == 0u);
}

}
