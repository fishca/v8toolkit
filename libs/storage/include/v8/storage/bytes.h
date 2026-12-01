#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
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

/// Sequential, bounds-checked writer over a mutable byte span; the mirror of
/// ByteReader.  Used by the write layer to patch pages and records in place.
class ByteWriter {
public:
    ByteWriter() = default;
    explicit ByteWriter(std::span<std::uint8_t> data) : data_(data) {}

    void reset(std::span<std::uint8_t> data) {
        data_ = data;
        position_ = 0;
    }

    std::span<std::uint8_t> data() const {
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

    bool putU8(std::uint8_t value) {
        if (remaining() < 1) {
            return false;
        }
        data_[position_++] = value;
        return true;
    }

    bool putU16(std::uint16_t value) {
        if (remaining() < 2) {
            return false;
        }
        data_[position_++] = static_cast<std::uint8_t>(value & 0xFF);
        data_[position_++] = static_cast<std::uint8_t>(value >> 8);
        return true;
    }

    bool putU32(std::uint32_t value) {
        if (remaining() < 4) {
            return false;
        }
        for (int shift = 0; shift < 32; shift += 8) {
            data_[position_++] = static_cast<std::uint8_t>(value >> shift);
        }
        return true;
    }

    bool putU64(std::uint64_t value) {
        if (remaining() < 8) {
            return false;
        }
        for (int shift = 0; shift < 64; shift += 8) {
            data_[position_++] = static_cast<std::uint8_t>(value >> shift);
        }
        return true;
    }

    bool putBytes(std::span<const std::uint8_t> bytes) {
        if (bytes.size() > remaining()) {
            return false;
        }
        for (const std::uint8_t byte : bytes) {
            data_[position_++] = byte;
        }
        return true;
    }

    /// Little-endian fixed-width helpers that do not move the position.
    static void u8At(std::span<std::uint8_t> data, std::size_t offset, std::uint8_t value) {
        if (offset < data.size()) {
            data[offset] = value;
        }
    }

    static void u16At(std::span<std::uint8_t> data, std::size_t offset, std::uint16_t value) {
        if (offset <= data.size() && data.size() - offset >= 2) {
            data[offset] = static_cast<std::uint8_t>(value & 0xFF);
            data[offset + 1] = static_cast<std::uint8_t>(value >> 8);
        }
    }

    static void u32At(std::span<std::uint8_t> data, std::size_t offset, std::uint32_t value) {
        if (offset > data.size() || data.size() - offset < 4) {
            return;
        }
        for (int shift = 0; shift < 32; shift += 8) {
            data[offset + static_cast<std::size_t>(shift / 8)] =
                static_cast<std::uint8_t>(value >> shift);
        }
    }

    static void u64At(std::span<std::uint8_t> data, std::size_t offset, std::uint64_t value) {
        if (offset > data.size() || data.size() - offset < 8) {
            return;
        }
        for (int shift = 0; shift < 64; shift += 8) {
            data[offset + static_cast<std::size_t>(shift / 8)] =
                static_cast<std::uint8_t>(value >> shift);
        }
    }

private:
    std::span<std::uint8_t> data_;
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

/// Parses hexadecimal text ("0x00ff10" or "00ff10"); returns nothing for an
/// odd number of digits or a non-hex character.
std::optional<std::vector<std::uint8_t>> parseHexBytes(std::u16string_view text);

} // namespace v8::storage
