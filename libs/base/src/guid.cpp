#include "v8/base/guid.h"

#include <chrono>
#include <random>

namespace v8::base {
namespace {

std::mt19937_64& randomEngine() {
    static thread_local std::mt19937_64 engine = [] {
        std::random_device device;
        std::seed_seq seed{
            device(), device(), device(), device(),
            static_cast<unsigned>(
                std::chrono::high_resolution_clock::now().time_since_epoch().count())};
        return std::mt19937_64(seed);
    }();
    return engine;
}

int hexValue(char16_t ch) {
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
}

std::u16string byteToHex(std::uint8_t value) {
    constexpr char16_t digits[] = u"0123456789abcdef";
    std::u16string result(2, u'0');
    result[0] = digits[(value >> 4) & 0x0F];
    result[1] = digits[value & 0x0F];
    return result;
}

} // namespace

Guid Guid::generate() {
    std::array<std::uint8_t, kByteCount> bytes{};
    std::mt19937_64& engine = randomEngine();
    for (std::size_t i = 0; i < bytes.size(); i += 8) {
        const std::uint64_t chunk = engine();
        for (std::size_t j = 0; j < 8 && i + j < bytes.size(); ++j) {
            bytes[i + j] = static_cast<std::uint8_t>((chunk >> (j * 8)) & 0xFF);
        }
    }
    // RFC 4122 version 4, variant 1.
    bytes[6] = static_cast<std::uint8_t>((bytes[6] & 0x0F) | 0x40);
    bytes[8] = static_cast<std::uint8_t>((bytes[8] & 0x3F) | 0x80);
    return Guid(bytes);
}

std::optional<Guid> Guid::parse(std::u16string_view text) {
    if (text.size() >= 2 && text.front() == u'{' && text.back() == u'}') {
        text.remove_prefix(1);
        text.remove_suffix(1);
    }

    std::array<std::uint8_t, kByteCount> bytes{};
    std::size_t byteIndex = 0;

    if (text.size() == 32) {
        for (std::size_t i = 0; i < 32; i += 2) {
            const int high = hexValue(text[i]);
            const int low = hexValue(text[i + 1]);
            if (high < 0 || low < 0) {
                return std::nullopt;
            }
            bytes[byteIndex++] = static_cast<std::uint8_t>((high << 4) | low);
        }
        return Guid(bytes);
    }

    if (text.size() != 36) {
        return std::nullopt;
    }

    for (std::size_t i = 0; i < text.size();) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (text[i] != u'-') {
                return std::nullopt;
            }
            ++i;
            continue;
        }
        if (i + 1 >= text.size()) {
            return std::nullopt;
        }
        const int high = hexValue(text[i]);
        const int low = hexValue(text[i + 1]);
        if (high < 0 || low < 0) {
            return std::nullopt;
        }
        if (byteIndex >= kByteCount) {
            return std::nullopt;
        }
        bytes[byteIndex++] = static_cast<std::uint8_t>((high << 4) | low);
        i += 2;
    }

    if (byteIndex != kByteCount) {
        return std::nullopt;
    }
    return Guid(bytes);
}

std::optional<Guid> Guid::parse(std::string_view text) {
    const std::u16string wide(text.begin(), text.end());
    return parse(std::u16string_view(wide));
}

std::u16string Guid::toString() const {
    std::u16string result;
    result.reserve(36);
    for (std::size_t i = 0; i < bytes_.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) {
            result.push_back(u'-');
        }
        result += byteToHex(bytes_[i]);
    }
    return result;
}

std::string Guid::toAsciiString() const {
    const std::u16string wide = toString();
    std::string result;
    result.reserve(wide.size());
    for (const char16_t ch : wide) {
        result.push_back(static_cast<char>(ch));
    }
    return result;
}

bool Guid::isNull() const {
    for (const std::uint8_t byte : bytes_) {
        if (byte != 0) {
            return false;
        }
    }
    return true;
}

} // namespace v8::base
