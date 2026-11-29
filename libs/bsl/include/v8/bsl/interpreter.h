#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "v8/bsl/ast.h"
#include "v8/bsl/value.h"

namespace v8::bsl {

struct RunResult {
    bool success = false;
    /// Human-readable error with a source position, empty on success.
    std::u16string error;
};

/// Tree-walking interpreter for the M0 subset of BSL.
///
/// The interpreter is single-threaded and stateful: one instance executes one
/// module at a time.  The UI runs it on the GUI thread for now; M2 moves
/// session execution to a worker (see docs/architecture/01-layers.md).
class Interpreter {
public:
    using OutputFn = std::function<void(const std::u16string&)>;

    Interpreter();
    ~Interpreter();

    Interpreter(const Interpreter&) = delete;
    Interpreter& operator=(const Interpreter&) = delete;

    /// Receives one message per Сообщить() call, without a trailing newline.
    void setOutput(OutputFn output);

    RunResult run(const Module& module);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace v8::bsl
