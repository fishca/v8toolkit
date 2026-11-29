#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace v8::base {

/// 128-bit identifier used for metadata objects, references and stored values.
/// Canonical text form is lower-case 8-4-4-4-12, exactly as 1C writes it.
class Guid {
public:
    static constexpr std::size_t kByteCount = 16;

    Guid() = default;
    explicit Guid(const std::array<std::uint8_t, kByteCount>& bytes) : bytes_(bytes) {}

    static Guid generate();

    static std::optional<Guid> parse(std::u16string_view text);
    static std::optional<Guid> parse(std::string_view text);

    std::u16string toString() const;
    std::string toAsciiString() const;

    bool isNull() const;

    const std::array<std::uint8_t, kByteCount>& bytes() const {
        return bytes_;
    }

    bool operator==(const Guid& other) const {
        return bytes_ == other.bytes_;
    }
    bool operator!=(const Guid& other) const {
        return !(*this == other);
    }
    bool operator<(const Guid& other) const {
        return bytes_ < other.bytes_;
    }

private:
    std::array<std::uint8_t, kByteCount> bytes_{};
};

} // namespace v8::base
