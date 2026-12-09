#ifndef AV_EXECUTOR_CONTEXT_WORK_HPP
#define AV_EXECUTOR_CONTEXT_WORK_HPP

#include <stdint.h>

struct ID3D11DeviceContext4;
struct ID3D11Predicate;

namespace av {

// Direct3D 11 predicates copies, updates, resolves and clears as well as draws, and the executor's own work on the
// immediate context (read-back staging, present, flip and share copies, exports, the compositor's planes) runs in a
// guest's context state, predicate and all. Between begin() and end() the guest's predicate is lifted so it never skips
// that work, and end() gives it back. Work nests: only the outermost begin() and end() touch the context.
class ExecutorContextWork {
public:
    ExecutorContextWork();
    ~ExecutorContextWork();
    ExecutorContextWork(const ExecutorContextWork &) = delete;
    ExecutorContextWork &operator=(const ExecutorContextWork &) = delete;
    ExecutorContextWork(ExecutorContextWork &&) = delete;
    ExecutorContextWork &operator=(ExecutorContextWork &&) = delete;

    void begin(ID3D11DeviceContext4 *context);
    void end();

private:
    ID3D11DeviceContext4 *context_;
    ID3D11Predicate      *lifted_;
    int32_t               value_;
    uint32_t              depth_;
};

}

#endif
