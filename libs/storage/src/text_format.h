#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace v8::storage::internal {

/// Node of the text format 1C uses to describe tables (the same format is
/// used by .cf containers and supplier configuration descriptions).
struct TextNode {
    enum class Kind { List, String, Number, Empty };

    Kind kind = Kind::Empty;
    std::string value;
    std::vector<TextNode> children;

    bool isList() const {
        return kind == Kind::List;
    }
    bool isString() const {
        return kind == Kind::String;
    }
    bool isNumber() const {
        return kind == Kind::Number;
    }
    /// Text of a scalar node; lists return an empty string.
    std::string_view scalar() const {
        return value;
    }
};

/// Parses one text-format value (normally a single outer list).  Returns
/// nullopt on malformed input and fills `error` with a Russian description.
std::optional<TextNode> parseText(std::string_view text, std::u16string* error = nullptr);

} // namespace v8::storage::internal
