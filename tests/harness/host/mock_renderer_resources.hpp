#ifndef AV_MOCK_RENDERER_RESOURCES_HPP
#define AV_MOCK_RENDERER_RESOURCES_HPP

#include "device/renderer/renderer_resources.hpp"

#include <cstddef>
#include <cstdint>

namespace av {

class MockHost;

class MockRendererResources final : public RendererResources {
public:
    static constexpr std::uint32_t max_lines = 64u;
    static constexpr std::size_t   max_path = 128u;
    static constexpr std::uint32_t max_held = 256u;
    static constexpr std::uint32_t max_answers = 16u;
    static constexpr std::size_t   answer_bytes = 128u;

    MockRendererResources(MockHost &qemu, const AvExecutorOps &executor);
    ~MockRendererResources();
    MockRendererResources(const MockRendererResources &) = delete;
    MockRendererResources &operator=(const MockRendererResources &) = delete;

    [[nodiscard]] Status map_region(int descriptor, std::uint64_t size, void *&base) override;
    void                 unmap_region(void *base, std::uint64_t size) override;
    void                 close_descriptor(int descriptor) override;
    FileIdentity         descriptor_identity(int descriptor) override;
    void                 take_interrupt_lines(const int *descriptors, std::uint32_t count) override;
    void                 drop_interrupt_lines() override;
    [[nodiscard]] Status load_executor(const char *path, std::uint32_t length, const AvExecutorOps *&ops) override;
    [[nodiscard]] Status send_answer(const std::uint8_t *bytes, std::size_t length, int descriptor) override;

    void          adopt(const int *descriptors, std::uint32_t count);
    void          refuse_executor();
    void          refuse_answers();
    std::uint32_t answers() const;
    bool          take_answer(std::uint8_t *bytes, std::size_t capacity, std::size_t &length, int &sent, int &crossed);
    void          load_executor_without_table();
    std::uint32_t live_descriptors() const;
    std::uint32_t live_mappings() const;
    std::uint32_t interrupt_lines() const;
    std::uint32_t executor_loads() const;
    const char   *executor_path() const;

private:
    struct Answer {
        std::uint8_t bytes[answer_bytes];
        std::size_t  length;
        int          sent;
        int          crossed;
    };

    MockHost             &qemu_;
    const AvExecutorOps &executor_;
    int                   held_[max_held];
    std::uint32_t         mappings_;
    int                   lines_[max_lines];
    bool                  refuse_executor_;
    bool                  load_nothing_;
    std::uint32_t         loads_;
    char                  path_[max_path];
    Answer                answers_[max_answers];
    std::uint32_t         first_answer_;
    std::uint32_t         answer_count_;
    bool                  refuse_answers_;
};

}

#endif
