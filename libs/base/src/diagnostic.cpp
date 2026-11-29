#include "v8/base/diagnostic.h"

#include <string>
#include <utility>

namespace v8::base {
namespace {

std::u16string unsignedToU16(std::uint32_t value) {
    const std::string digits = std::to_string(value);
    return std::u16string(digits.begin(), digits.end());
}

} // namespace

void DiagnosticSink::error(SourceSpan span, std::u16string message) {
    add(Severity::Error, span, std::move(message));
}

void DiagnosticSink::warning(SourceSpan span, std::u16string message) {
    add(Severity::Warning, span, std::move(message));
}

void DiagnosticSink::info(SourceSpan span, std::u16string message) {
    add(Severity::Info, span, std::move(message));
}

bool DiagnosticSink::hasErrors() const {
    for (const Diagnostic& diagnostic : diagnostics_) {
        if (diagnostic.severity == Severity::Error) {
            return true;
        }
    }
    return false;
}

void DiagnosticSink::clear() {
    diagnostics_.clear();
}

void DiagnosticSink::add(Severity severity, SourceSpan span, std::u16string message) {
    diagnostics_.push_back(Diagnostic{severity, std::move(message), span});
}

std::u16string severityName(Severity severity) {
    switch (severity) {
    case Severity::Error:
        return u"Ошибка";
    case Severity::Warning:
        return u"Предупреждение";
    case Severity::Info:
        return u"Информация";
    }
    return u"Сообщение";
}

std::u16string formatDiagnostic(const Diagnostic& diagnostic) {
    std::u16string result = severityName(diagnostic.severity);
    result += u" (строка ";
    result += unsignedToU16(diagnostic.span.begin.line);
    result += u", колонка ";
    result += unsignedToU16(diagnostic.span.begin.column);
    result += u"): ";
    result += diagnostic.message;
    return result;
}

} // namespace v8::base
