#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace v8::storage {

/// Sequential, bounds-checked reader over a byte span.
///
/// Database structures are little-endian; every accessor validates the range
/// and returns false instead of reading past the end, so a truncated or
/// damaged file produces a diagnostic rather than undefined behaviour.
class ByteReader {
public:
    ByteReader() = default;
    explicit ByteReader(std::span<const std::uint8_t> data) : data_(data) {}

    void reset(std::span<const std::uint8_t> data) {
        data_ = data;
        position_ = 0;
    }

    std::span<const std::uint8_t> data() const {
        return data_;
    }
    std::size_t position() const {
        return position_;
    }
    std::size_t size() const {
        return data_.size();
    }
    std::size_t remaining() const {
        return position_ <= data_.size() ? data_.size() - position_ : 0;
    }
    bool atEnd() const {
        return position_ >= data_.size();
    }

    bool seek(std::size_t offset) {
        if (offset > data_.size()) {
            return false;
        }
        position_ = offset;
        return true;
    }

    bool skip(std::size_t count) {
        if (count > remaining()) {
            return false;
        }
        position_ += count;
        return true;
    }

    bool readU8(std::uint8_t& value) {
        if (remaining() < 1) {
            return false;
        }
        value = data_[position_++];
        return true;
    }

    bool readU16(std::uint16_t& value) {
        if (remaining() < 2) {
            return false;
        }
        value = static_cast<std::uint16_t>(data_[position_]) |
                static_cast<std::uint16_t>(data_[position_ + 1] << 8);
        position_ += 2;
        return true;
    }

    bool readU32(std::uint32_t& value) {
        if (remaining() < 4) {
            return false;
        }
        value = static_cast<std::uint32_t>(data_[position_]) |
                (static_cast<std::uint32_t>(data_[position_ + 1]) << 8) |
                (static_cast<std::uint32_t>(data_[position_ + 2]) << 16) |
                (static_cast<std::uint32_t>(data_[position_ + 3]) << 24);
        position_ += 4;
        return true;
    }

    bool readI32(std::int32_t& value) {
        std::uint32_t raw = 0;
        if (!readU32(raw)) {
            return false;
        }
        value = static_cast<std::int32_t>(raw);
        return true;
    }

    bool readU64(std::uint64_t& value) {
        std::uint32_t low = 0;
        std::uint32_t high = 0;
        if (!readU32(low) || !readU32(high)) {
            return false;
        }
        value = (static_cast<std::uint64_t>(high) << 32) | low;
        return true;
    }

    /// Returns the next `count` bytes without consuming them.
    bool peekBytes(std::size_t count, std::span<const std::uint8_t>& out) const {
        if (count > remaining()) {
            return false;
        }
        out = data_.subspan(position_, count);
        return true;
    }

    bool readBytes(std::size_t count, std::span<const std::uint8_t>& out) {
        if (!peekBytes(count, out)) {
            return false;
        }
        position_ += count;
        return true;
    }

    /// Little-endian fixed-width helpers that do not move the position.
    static std::uint32_t u32At(std::span<const std::uint8_t> data, std::size_t offset,
                               std::uint32_t fallback = 0) {
        if (offset > data.size() || data.size() - offset < 4) {
            return fallback;
        }
        return static_cast<std::uint32_t>(data[offset]) |
               (static_cast<std::uint32_t>(data[offset + 1]) << 8) |
               (static_cast<std::uint32_t>(data[offset + 2]) << 16) |
               (static_cast<std::uint32_t>(data[offset + 3]) << 24);
    }

    static std::uint16_t u16At(std::span<const std::uint8_t> data, std::size_t offset,
                               std::uint16_t fallback = 0) {
        if (offset > data.size() || data.size() - offset < 2) {
            return fallback;
        }
        return static_cast<std::uint16_t>(data[offset]) |
               static_cast<std::uint16_t>(data[offset + 1] << 8);
    }

private:
    std::span<const std::uint8_t> data_;
    std::size_t position_ = 0;
};

/// UTF-16LE text stored without a terminator, as 1C writes table names and
/// string values.
std::u16string decodeUtf16Le(std::span<const std::uint8_t> bytes);

/// Inverse of decodeUtf16Le, used by tests and future write support.
std::vector<std::uint8_t> encodeUtf16Le(std::u16string_view text);

/// Trims trailing zero bytes and decodes the rest as UTF-16LE; used for fixed
/// width string fields that are padded with zeros.
std::u16string decodeUtf16LePadded(std::span<const std::uint8_t> bytes);

/// Lower-case hexadecimal text, e.g. "00ff10".
std::u16string toHexLower(std::span<const std::uint8_t> bytes);

} // namespace v8::storage
