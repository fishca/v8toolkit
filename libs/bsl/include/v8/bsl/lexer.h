#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "v8/base/diagnostic.h"
#include "v8/bsl/token.h"

namespace v8::bsl {

/// Splits BSL source into tokens.  BSL is case-insensitive, supports Russian
/// and English keyword synonyms and treats `//` as a line comment.
/// Preprocessor directives (`#Область`, `#Если`, ...) are skipped: they are
/// not executed by M0 (see docs/architecture/03-language.md).
std::vector<Token> tokenize(std::u16string_view source, base::DiagnosticSink& diagnostics);

} // namespace v8::bsl
