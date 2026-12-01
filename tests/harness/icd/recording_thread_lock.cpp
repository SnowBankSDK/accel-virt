#include "harness/icd/recording_thread_lock.hpp"

#include "harness/framework/test_registry.hpp"
#include "harness/icd/lock_trace.hpp"

namespace av {

RecordingThreadLock::RecordingThreadLock(LockTrace &trace, char letter)
    : trace_(trace), letter_(letter), held_(false), elsewhere_(false), acquisitions_(0u), shared_(false),
      shared_acquisitions_(0u), violations_(0u) {}

RecordingThreadLock::~RecordingThreadLock()
{
    TestRegistry &registry = TestRegistry::instance();
    if (violations_ != 0u)
        registry.record_failure(__FILE__, __LINE__, "lock %c: %u unclaimed violation(s)", letter_, violations_);
    if (held_ || shared_) registry.record_failure(__FILE__, __LINE__, "lock %c still held", letter_);
}

void RecordingThreadLock::acquire()
{
    trace_.append(letter_);
    if (held_ || shared_) {
        violations_++;
        return;
    }
    held_ = true;
    acquisitions_++;
}

// One thread taking an SRW lock it already holds, in either mode, deadlocks once a writer waits.
void RecordingThreadLock::acquire_shared()
{
    trace_.append(letter_);
    if (held_ || shared_) {
        violations_++;
        return;
    }
    shared_ = true;
    shared_acquisitions_++;
}

void RecordingThreadLock::release_shared()
{
    trace_.append(static_cast<char>(letter_ | lower_case));
    if (!shared_) {
        violations_++;
        return;
    }
    shared_ = false;
}

bool RecordingThreadLock::try_acquire()
{
    if (held_ || shared_ || elsewhere_) {
        trace_.append('!');
        return false;
    }
    acquire();
    return true;
}

void RecordingThreadLock::held_elsewhere(bool held) { elsewhere_ = held; }

void RecordingThreadLock::release()
{
    trace_.append(static_cast<char>(letter_ | lower_case));
    if (!held_) {
        violations_++;
        return;
    }
    held_ = false;
}

bool          RecordingThreadLock::held() const { return held_; }
std::uint32_t RecordingThreadLock::acquisitions() const { return acquisitions_; }
bool          RecordingThreadLock::held_shared() const { return shared_; }
std::uint32_t RecordingThreadLock::shared_acquisitions() const { return shared_acquisitions_; }

bool RecordingThreadLock::claim_violation()
{
    if (violations_ == 0u) return false;
    violations_--;
    return true;
}

}
