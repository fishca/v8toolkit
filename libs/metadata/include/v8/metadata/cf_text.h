#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace v8::metadata::cf {

/// One value of the 1C text format used for the descriptor files inside
/// `.cf`, `.cfe`, `.epf` and `.erf` containers.
///
/// The format is a subset of JSON without object keys: a value is either a
/// list `{a, b, c}`, a quoted string `"..."` (a doubled quote escapes one),
/// or a bare token such as a number or a GUID.  Empty positions between
/// commas are significant: `{2,}` has two children, the second one empty.
struct TextNode {
    enum class Kind { List, String, Value };

    Kind kind = Kind::Value;
    std::u16string value;
    std::vector<TextNode> children;

    bool isList() const {
        return kind == Kind::List;
    }
    bool isScalar() const {
        return kind != Kind::List;
    }
    bool isString() const {
        return kind == Kind::String;
    }
    bool isInteger() const;
    bool isGuid() const;
    bool isEmpty() const {
        return kind == Kind::List ? children.empty() : value.empty();
    }

    std::int64_t toInteger(bool* ok = nullptr) const;
    std::u16string normalizedGuid() const;

    /// Scalar text of a non-list node; empty for a list.
    std::u16string scalar() const {
        return kind == Kind::List ? std::u16string() : value;
    }

    const TextNode* child(std::size_t index) const;
    TextNode* child(std::size_t index);
};

struct TextError {
    std::size_t line = 0;
    std::size_t column = 0;
    std::u16string message;

    bool isValid() const {
        return line > 0;
    }
    std::u16string toString() const;
};

/// Parses exactly one value and rejects trailing data.
bool parseText(std::u16string_view text, TextNode& root, TextError* error = nullptr);

/// Parses one or more values separated by commas.  A single value yields the
/// value itself, several values yield a list of them; extension `configinfo`
/// files are written that way.
bool parseSequence(std::u16string_view text, TextNode& root, TextError* error = nullptr);

/// Decodes a descriptor payload.  Handles UTF-8 and UTF-16 with a BOM,
/// UTF-16 without a BOM, and Windows-1251, which 1C 8.0 wrote for older
/// configurations.  `encodingName` receives the detected encoding.
std::optional<std::u16string> decodeText(std::span<const std::uint8_t> data,
                                         std::u16string* encoding = nullptr);

/// Text form of a GUID, as 1C writes it: lower-case 8-4-4-4-12.
bool isGuidText(std::u16string_view text);
std::u16string normalizeGuidText(std::u16string_view text);

} // namespace v8::metadata::cf
