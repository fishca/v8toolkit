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

/// Layout of the written text.  The default writes one value per line for
/// lists that have several children, which matches how 1C lays out descriptor
/// and template files; `multilineFrom = 0` keeps everything on one line.
struct TextWriteOptions {
    std::size_t multilineFrom = 2;
    std::size_t indentWidth = 2;
};

/// Text form of a value — the inverse of `parseText`.
///
/// `parseText(serializeText(node))` yields the same tree: empty positions stay
/// (`{2,}` has two children, the second one empty), a quote inside a string is
/// doubled (`"a""b"`) and newlines inside a string are written as they are,
/// because 1C keeps multi-line cell text that way.
///
/// A `Value` node is written as a bare token, so its text must not contain a
/// comma, a brace or a quote and must not start or end with a blank — those
/// nodes come from the parser that way.  `String` and `List` nodes are always
/// safe.
std::u16string serializeText(const TextNode& root,
                             const TextWriteOptions& options = TextWriteOptions{});

/// Text form laid out the way 1C writes it: a nested list starts on a new line
/// without indentation, and when the last child of a list is itself a list the
/// closing brace moves to a new line.  Scalars stay on the line where the value
/// started.  Used for table documents, where the layout must match the platform
/// so that a rewritten file differs only in what was actually edited.
std::u16string serializeText1C(const TextNode& root);

/// Decodes a descriptor payload.  Handles UTF-8 and UTF-16 with a BOM,
/// UTF-16 without a BOM, and Windows-1251, which 1C 8.0 wrote for older
/// configurations.  `encodingName` receives the detected encoding.
std::optional<std::u16string> decodeText(std::span<const std::uint8_t> data,
                                         std::u16string* encoding = nullptr);

/// Text form of a GUID, as 1C writes it: lower-case 8-4-4-4-12.
bool isGuidText(std::u16string_view text);
std::u16string normalizeGuidText(std::u16string_view text);

} // namespace v8::metadata::cf
