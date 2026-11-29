#include "v8/base/string_utils.h"

#include <cstdint>
#include <string>

namespace v8::base {
namespace {

constexpr char16_t kReplacement = u'\uFFFD';

void appendCodePoint(std::u16string& out, char32_t codePoint) {
    if (codePoint <= 0xFFFF) {
        out.push_back(static_cast<char16_t>(codePoint));
        return;
    }
    codePoint -= 0x10000;
    out.push_back(static_cast<char16_t>(0xD800 + (codePoint >> 10)));
    out.push_back(static_cast<char16_t>(0xDC00 + (codePoint & 0x3FF)));
}

char32_t decodeUtf8(std::string_view text, std::size_t& index) {
    const auto byte = [&](std::size_t i) -> std::uint8_t {
        return static_cast<std::uint8_t>(text[i]);
    };

    const std::uint8_t first = byte(index);
    if (first < 0x80) {
        ++index;
        return first;
    }

    int length = 0;
    char32_t codePoint = 0;
    if ((first & 0xE0) == 0xC0) {
        length = 2;
        codePoint = first & 0x1F;
    } else if ((first & 0xF0) == 0xE0) {
        length = 3;
        codePoint = first & 0x0F;
    } else if ((first & 0xF8) == 0xF0) {
        length = 4;
        codePoint = first & 0x07;
    } else {
        ++index;
        return kReplacement;
    }

    if (index + static_cast<std::size_t>(length) > text.size()) {
        ++index;
        return kReplacement;
    }

    for (int i = 1; i < length; ++i) {
        const std::uint8_t next = byte(index + static_cast<std::size_t>(i));
        if ((next & 0xC0) != 0x80) {
            ++index;
            return kReplacement;
        }
        codePoint = (codePoint << 6) | (next & 0x3F);
    }

    const bool overlong = (length == 2 && codePoint < 0x80) || (length == 3 && codePoint < 0x800) ||
                          (length == 4 && codePoint < 0x10000);
    const bool surrogate = codePoint >= 0xD800 && codePoint <= 0xDFFF;
    if (overlong || surrogate || codePoint > 0x10FFFF) {
        ++index;
        return kReplacement;
    }

    index += static_cast<std::size_t>(length);
    return codePoint;
}

void appendUtf8(std::string& out, char32_t codePoint) {
    if (codePoint < 0x80) {
        out.push_back(static_cast<char>(codePoint));
    } else if (codePoint < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (codePoint >> 6)));
        out.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
    } else if (codePoint < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (codePoint >> 12)));
        out.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (codePoint >> 18)));
        out.push_back(static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
    }
}

} // namespace

std::string toUtf8(std::u16string_view text) {
    std::string result;
    result.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        char32_t codePoint = text[i];
        if (codePoint >= 0xD800 && codePoint <= 0xDBFF) {
            if (i + 1 < text.size()) {
                const char32_t low = text[i + 1];
                if (low >= 0xDC00 && low <= 0xDFFF) {
                    codePoint = 0x10000 + ((codePoint - 0xD800) << 10) + (low - 0xDC00);
                    ++i;
                } else {
                    codePoint = kReplacement;
                }
            } else {
                codePoint = kReplacement;
            }
        } else if (codePoint >= 0xDC00 && codePoint <= 0xDFFF) {
            codePoint = kReplacement;
        }
        appendUtf8(result, codePoint);
    }
    return result;
}

std::u16string fromUtf8(std::string_view text) {
    std::u16string result;
    result.reserve(text.size());
    std::size_t index = 0;
    while (index < text.size()) {
        appendCodePoint(result, decodeUtf8(text, index));
    }
    return result;
}

char16_t toLowerChar(char16_t ch) {
    if (ch >= u'A' && ch <= u'Z') {
        return static_cast<char16_t>(ch + (u'a' - u'A'));
    }
    if (ch >= u'А' && ch <= u'Я') {
        return static_cast<char16_t>(ch + 0x20);
    }
    if (ch == u'Ё') {
        return u'ё';
    }
    return ch;
}

char16_t toUpperChar(char16_t ch) {
    if (ch >= u'a' && ch <= u'z') {
        return static_cast<char16_t>(ch - (u'a' - u'A'));
    }
    if (ch >= u'а' && ch <= u'я') {
        return static_cast<char16_t>(ch - 0x20);
    }
    if (ch == u'ё') {
        return u'Ё';
    }
    return ch;
}

std::u16string foldCase(std::u16string_view text) {
    std::u16string result;
    result.reserve(text.size());
    for (const char16_t ch : text) {
        result.push_back(toLowerChar(ch));
    }
    return result;
}

std::u16string toUpper(std::u16string_view text) {
    std::u16string result;
    result.reserve(text.size());
    for (const char16_t ch : text) {
        result.push_back(toUpperChar(ch));
    }
    return result;
}

bool equalsIgnoreCase(std::u16string_view lhs, std::u16string_view rhs) {
    if (lhs.size() != rhs.size()) {
        return false;
    }
    for (std::size_t i = 0; i < lhs.size(); ++i) {
        if (toLowerChar(lhs[i]) != toLowerChar(rhs[i])) {
            return false;
        }
    }
    return true;
}

std::u16string trim(std::u16string_view text) {
    const auto isSpace = [](char16_t ch) {
        return ch == u' ' || ch == u'\t' || ch == u'\r' || ch == u'\n' || ch == u'\v' ||
               ch == u'\f' || ch == u'\u00A0';
    };
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && isSpace(text[begin])) {
        ++begin;
    }
    while (end > begin && isSpace(text[end - 1])) {
        --end;
    }
    return std::u16string(text.substr(begin, end - begin));
}

} // namespace v8::base
