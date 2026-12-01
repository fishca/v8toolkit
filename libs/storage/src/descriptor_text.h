#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace v8::storage::internal {

/// Table descriptor text helpers (1cd-format.md §6).  The repacker and the
/// table creator both have to replace the `{"Files",d,b,i}` node with page
/// numbers that are only known after the objects are written.

/// Position of the last `{"Files",` node, or npos.
inline std::size_t filesNodePosition(std::string_view text) {
    return text.rfind("{\"Files\",");
}

/// Parses the numbers of the last `{"Files",d,b,i}` node.
inline bool parseFilesNode(std::string_view text, std::uint32_t* data, std::uint32_t* blob,
                           std::uint32_t* index) {
    const std::size_t position = filesNodePosition(text);
    if (position == std::string_view::npos) {
        return false;
    }
    std::size_t cursor = position + 9;
    std::uint32_t values[3] = {0, 0, 0};
    for (int i = 0; i < 3; ++i) {
        while (cursor < text.size() &&
               (text[cursor] == ' ' || text[cursor] == '\r' || text[cursor] == '\n')) {
            ++cursor;
        }
        std::uint64_t value = 0;
        bool any = false;
        while (cursor < text.size() && text[cursor] >= '0' && text[cursor] <= '9') {
            value = value * 10 + static_cast<std::uint64_t>(text[cursor] - '0');
            ++cursor;
            any = true;
        }
        if (!any || value > 0xFFFFFFFFull) {
            return false;
        }
        values[i] = static_cast<std::uint32_t>(value);
        while (cursor < text.size() && text[cursor] == ' ') {
            ++cursor;
        }
        if (i < 2) {
            if (cursor >= text.size() || text[cursor] != ',') {
                return false;
            }
            ++cursor;
        }
    }
    *data = values[0];
    *blob = values[1];
    *index = values[2];
    return true;
}

/// Returns `text` with the numbers of the `{"Files",…}` node replaced.
inline std::string withFilesNode(std::string_view text, std::uint32_t data, std::uint32_t blob,
                                 std::uint32_t index) {
    const std::size_t position = filesNodePosition(text);
    if (position == std::string_view::npos) {
        return std::string(text);
    }
    const std::size_t close = text.find('}', position);
    std::string result(text.substr(0, position));
    result += "{\"Files\"," + std::to_string(data) + "," + std::to_string(blob) + "," +
              std::to_string(index) + "}";
    if (close != std::string_view::npos) {
        result += text.substr(close + 1);
    }
    return result;
}

} // namespace v8::storage::internal
