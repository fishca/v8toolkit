#include "v8/storage/bytes.h"

#include <vector>

namespace v8::storage {

std::u16string decodeUtf16Le(std::span<const std::uint8_t> bytes) {
    std::u16string text;
    text.reserve(bytes.size() / 2);
    for (std::size_t i = 0; i + 1 < bytes.size(); i += 2) {
        const char16_t ch = static_cast<char16_t>(static_cast<std::uint16_t>(bytes[i]) |
                                                  (static_cast<std::uint16_t>(bytes[i + 1]) << 8));
        text.push_back(ch);
    }
    return text;
}

std::vector<std::uint8_t> encodeUtf16Le(std::u16string_view text) {
    std::vector<std::uint8_t> bytes;
    bytes.reserve(text.size() * 2);
    for (const char16_t ch : text) {
        const auto value = static_cast<std::uint16_t>(ch);
        bytes.push_back(static_cast<std::uint8_t>(value & 0xFF));
        bytes.push_back(static_cast<std::uint8_t>(value >> 8));
    }
    return bytes;
}

std::u16string decodeUtf16LePadded(std::span<const std::uint8_t> bytes) {
    std::size_t end = bytes.size();
    if (end % 2 != 0) {
        --end; // a dangling byte cannot be part of a UTF-16 code unit
    }
    while (end >= 2 && bytes[end - 1] == 0 && bytes[end - 2] == 0) {
        end -= 2;
    }
    return decodeUtf16Le(bytes.first(end));
}

std::u16string toHexLower(std::span<const std::uint8_t> bytes) {
    static constexpr char16_t kDigits[] = u"0123456789abcdef";
    std::u16string text;
    text.reserve(bytes.size() * 2);
    for (const std::uint8_t byte : bytes) {
        text.push_back(kDigits[byte >> 4]);
        text.push_back(kDigits[byte & 0x0F]);
    }
    return text;
}

std::optional<std::vector<std::uint8_t>> parseHexBytes(std::u16string_view text) {
    std::size_t begin = 0;
    if (text.size() >= 2 && text[0] == u'0' && (text[1] == u'x' || text[1] == u'X')) {
        begin = 2;
    }
    const std::size_t digits = text.size() - begin;
    if (digits == 0 || digits % 2 != 0) {
        return std::nullopt;
    }
    auto valueOf = [](char16_t ch) -> int {
        if (ch >= u'0' && ch <= u'9') {
            return static_cast<int>(ch - u'0');
        }
        if (ch >= u'a' && ch <= u'f') {
            return static_cast<int>(ch - u'a') + 10;
        }
        if (ch >= u'A' && ch <= u'F') {
            return static_cast<int>(ch - u'A') + 10;
        }
        return -1;
    };
    std::vector<std::uint8_t> out;
    out.reserve(digits / 2);
    for (std::size_t i = begin; i < text.size(); i += 2) {
        const int high = valueOf(text[i]);
        const int low = valueOf(text[i + 1]);
        if (high < 0 || low < 0) {
            return std::nullopt;
        }
        out.push_back(static_cast<std::uint8_t>((high << 4) | low));
    }
    return out;
}

} // namespace v8::storage
