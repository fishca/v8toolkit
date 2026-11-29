#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace v8::base {

struct SourcePosition {
    std::uint32_t line = 1;
    std::uint32_t column = 1;
    std::size_t offset = 0;
};

struct SourceSpan {
    SourcePosition begin;
    SourcePosition end;
};

enum class Severity { Error, Warning, Info };

struct Diagnostic {
    Severity severity = Severity::Error;
    std::u16string message;
    SourceSpan span;
};

class DiagnosticSink {
public:
    void error(SourceSpan span, std::u16string message);
    void warning(SourceSpan span, std::u16string message);
    void info(SourceSpan span, std::u16string message);

    bool hasErrors() const;
    const std::vector<Diagnostic>& diagnostics() const {
        return diagnostics_;
    }

    void clear();

private:
    void add(Severity severity, SourceSpan span, std::u16string message);

    std::vector<Diagnostic> diagnostics_;
};

std::u16string severityName(Severity severity);

/// "строка 3, колонка 5: сообщение"
std::u16string formatDiagnostic(const Diagnostic& diagnostic);

} // namespace v8::base
