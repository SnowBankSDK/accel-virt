#ifndef AV_OBJECT_STORAGE_HPP
#define AV_OBJECT_STORAGE_HPP

#include "core/support/status.hpp"
#include "core/trace/function_scope.hpp"

#include <new>

namespace av {

template <typename T>
class ObjectStorage {
public:
    // Starting it names the one byte beside the room, not the room: zeroing the room touched every page kept for
    // objects not made yet, 0.9 GiB in an executor that had opened no session.
    constexpr ObjectStorage() : unused_(0u), constructed_(false) {}
    ObjectStorage(const ObjectStorage &) = delete;
    ObjectStorage &operator=(const ObjectStorage &) = delete;

    template <typename... Arguments>
    [[nodiscard]] Status construct(Arguments &&...arguments)
    {
        AV_SCOPE("ObjectStorage::construct");
        if (constructed_) return Status::invalid_state;
        ::new (address()) T(static_cast<Arguments &&>(arguments)...);
        constructed_ = true;
        return Status::ok;
    }

    void destroy()
    {
        AV_SCOPE("ObjectStorage::destroy");
        if (!constructed_) return;
        constructed_ = false;
        object().~T();
    }

    void forget()
    {
        AV_SCOPE("ObjectStorage::forget");
        constructed_ = false;
    }

    bool     constructed() const
    {
        AV_SCOPE("ObjectStorage::constructed");
        return constructed_;
    }
    T       &object()
    {
        AV_SCOPE("ObjectStorage::object");
        return *static_cast<T *>(address());
    }
    const T &object() const
    {
        AV_SCOPE("ObjectStorage::object");
        return *static_cast<const T *>(address());
    }
    void       *address()
    {
        AV_SCOPE("ObjectStorage::address");
        return bytes_;
    }
    const void *address() const
    {
        AV_SCOPE("ObjectStorage::address");
        return bytes_;
    }

private:
    // Zeroed by value-initializing in the constructor, not by `= {}`: an unoptimized build turns `= {}` into
    // a checked byte loop, and an ExecutorRoot's 800 MB of slots then took seconds to construct.
    union {
        alignas(T) unsigned char bytes_[sizeof(T)];
        unsigned char            unused_;
    };
    bool constructed_;
};

}

#endif
