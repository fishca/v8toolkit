#pragma once

#include <memory>
#include <string_view>

#include "v8/base/diagnostic.h"
#include "v8/bsl/ast.h"
#include "v8/bsl/lexer.h"

namespace v8::bsl {

/// Parses a module.  On any syntax error `module` is null and diagnostics
/// contain at least one error; the parser stops at the first error in M0.
std::unique_ptr<Module> parseModule(std::u16string_view source, base::DiagnosticSink& diagnostics);

} // namespace v8::bsl
