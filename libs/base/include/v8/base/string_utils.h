#pragma once

#include <string>
#include <string_view>

namespace v8::base {

/// UTF-16 <-> UTF-8 conversion.  Invalid input sequences are replaced with
/// U+FFFD: the toolkit never throws on user-supplied text.
std::string toUtf8(std::u16string_view text);
std::u16string fromUtf8(std::string_view text);

/// Case mapping for ASCII and Cyrillic (the alphabets BSL identifiers use).
/// Full Unicode case folding is intentionally out of scope for M0; the
/// limitation is documented in ADR-0002.
char16_t toLowerChar(char16_t ch);
char16_t toUpperChar(char16_t ch);

std::u16string foldCase(std::u16string_view text);
std::u16string toUpper(std::u16string_view text);

/// 1C compares strings case-insensitively; this is the helper for that rule.
bool equalsIgnoreCase(std::u16string_view lhs, std::u16string_view rhs);

/// Trims ASCII whitespace and U+00A0.
std::u16string trim(std::u16string_view text);

} // namespace v8::base
