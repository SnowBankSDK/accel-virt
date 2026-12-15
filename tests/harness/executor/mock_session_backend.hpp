#ifndef AV_MOCK_SESSION_BACKEND_HPP
#define AV_MOCK_SESSION_BACKEND_HPP

#include "executor/owned_fd.hpp"
#include "executor/session_backend.hpp"
#include "executor/source_memory.hpp"
#include "executor/sharing/driver_uuids.hpp"
#include "executor/sharing/shared_image_shape.hpp"

#include <cstddef>
#include <cstdint>
#include <pthread.h>

namespace av {

class MockSessionBackend final : public SessionBackend {
public:
    static constexpr std::uint32_t echo_id = 0x10001u;
    static constexpr std::uint32_t long_answer_id = 0x10002u;
    static constexpr std::uint32_t malformed_id = 0x10003u;
    static constexpr std::uint32_t greedy_id = 0x10004u;
    static constexpr std::uint32_t lose_id = 0x10005u;
    static constexpr std::uint32_t roomy_id = 0x10006u;
    static constexpr std::uint64_t wire_offset = 0x2000u;
    static constexpr std::uint64_t object_handle = 0x9000u;
    static constexpr std::uint64_t detail_mask = 0xD000000000000000u;

    MockSessionBackend();

    void          set_answer_bytes(std::size_t bytes);
    std::uint32_t ran() const;
    void          set_adopts(bool adopts);
    void          set_one_handle(bool one);
    void          set_progress(std::uint64_t marked, std::uint64_t reached);
    std::uint32_t adopted() const;
    std::uint32_t abandoned() const;

    bool knows(std::uint32_t command_id) const override;
    [[nodiscard]] bool run(std::uint32_t command_id, WireReader &payload, WireWriter &reply,
                           WireArena &arena) override;
    bool lost() const override;
    [[nodiscard]] bool lose_device() override;
    void set_losable(bool losable);
    void lose_elsewhere();
    void end_batch() override;
    void await_batch() override;
    [[nodiscard]] bool drain(TeardownBudget &budget) override;
    void          set_drains_in_time(bool in_time);
    void          hold_drains(bool held);
    void          hold_shut_downs(bool held);
    bool          inside_shut_down() const;
    bool          drained_on(pthread_t thread) const;
    std::uint32_t drains() const;
    std::uint32_t finished_drains() const;
    std::uint32_t drains_before_first_release() const;
    std::uint32_t abandoned_before_drain() const;
    bool poll() override;
    void gpu_progress(uint64_t &marked, uint64_t &reached) const override;
    void bind_signal(void (*signal)(void *context), void *context) override;
    bool signal();
    [[nodiscard]] bool adopt(SourceMemory &memory, const BlobRole &role, std::uint64_t &handle) override;
    void abandon(const SourceMemory &memory, std::uint64_t handle) override;
    void unbind_arena(const SourceMemory &memory) override;
    void retire_arena(const SourceMemory &memory) override;
    std::uint32_t unbound() const;
    std::uint32_t unbound_when_retired() const;
    [[nodiscard]] bool export_object(std::uint32_t kind, std::uint64_t wire_handle, SharedPayload &payload) override;
    [[nodiscard]] bool import_object(std::uint32_t kind, const SharedPayload &payload, std::uint64_t size,
                                     const av::SharedImageShape &shape, std::uint64_t into,
                                     std::uint64_t &wire_handle, std::uint64_t &detail) override;
    // Exports as a driver of these UUIDs would, and imports an OPAQUE_FD payload only through the rule, as a driver of
    // the importing UUIDs.
    void export_as(std::uint32_t handle_kind, const DriverUuids &exporter);
    void import_as(const DriverUuids &importer);
    int  imported_descriptor() const { return descriptor_; }
    const av::SharedImageShape &imported_shape() const { return imported_shape_; }
    std::uint64_t               imported_size() const { return imported_size_; }
    void                        export_bytes(std::uint64_t bytes) { export_bytes_ = bytes; }
    void               release_object(std::uint32_t kind, std::uint64_t wire_handle, std::uint64_t detail) override;

    void          use_host_ram(ByteLedger *ledger, std::uint64_t limit) override;
    void          lease_from(SessionLease *lease) override;
    ByteLedger   *host_ram_ledger() const;
    std::uint64_t host_ram_limit() const;
    void          shut_down() override;
    std::uint32_t shut_downs() const;
    void          let_go_of_thread() override;
    std::uint32_t let_goes() const;
    void          leave_device() override;
    std::uint32_t left_devices() const;
    std::uint32_t abandoned_before_shut_down() const;
    std::uint32_t released_before_shut_down() const;

    void          set_shares(bool shares);
    std::uint32_t exported_objects() const;
    std::uint32_t imported_objects() const;
    std::uint32_t released_objects() const;
    std::uint64_t last_released_detail() const;
    void          before_next_export(void (*during)(void *context), void *context);

private:
    av::SharedImageShape imported_shape_;
    std::uint64_t        imported_size_ = 0u;
    std::uint64_t        export_bytes_ = 0u;
    std::size_t   answer_bytes_;
    std::uint32_t ran_;
    std::uint32_t adopted_;
    std::uint32_t abandoned_;
    std::uint32_t unbound_;
    std::uint32_t unbound_when_retired_;
    bool          lost_;
    bool          losable_;
    bool          adopts_;
    bool          one_handle_ = false;
    std::uint64_t marked_;
    std::uint64_t reached_;
    bool          shares_;
    std::uint32_t exported_objects_;
    std::uint32_t imported_objects_;
    std::uint32_t released_objects_;
    std::uint64_t last_released_detail_ = 0u;
    std::uint32_t shut_downs_ = 0u;
    std::uint32_t let_goes_ = 0u;
    std::uint32_t left_devices_ = 0u;
    std::uint32_t drains_ = 0u;
    std::uint32_t finished_drains_ = 0u;
    bool          drains_in_time_ = true;
    bool          drains_held_ = false;
    bool          shut_downs_held_ = false;
    bool          inside_shut_down_ = false;
    ByteLedger   *host_ram_ledger_ = nullptr;
    std::uint64_t host_ram_limit_ = 0u;
    pthread_t     drained_on_ = pthread_self();
    bool          drained_ = false;
    std::uint32_t drains_before_first_release_ = 0u;
    std::uint32_t abandoned_before_drain_ = 0u;
    std::uint32_t abandoned_before_shut_down_ = 0u;
    std::uint32_t released_before_shut_down_ = 0u;
    int           descriptor_;
    std::uint32_t export_kind_;
    DriverUuids   exporter_;
    DriverUuids   importer_;
    void        (*signal_)(void *context);
    void         *signal_context_;
    void        (*during_export_)(void *context);
    void         *during_export_context_;
};

}

#endif
