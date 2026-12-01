#include "v8/storage/deflate.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace v8::storage {

namespace {

constexpr std::size_t kMaxStoredBlock = 65535;

void appendByte(std::vector<std::uint8_t>& out, std::uint8_t value) {
    out.push_back(value);
}

void appendU16(std::vector<std::uint8_t>& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
}

} // namespace

std::vector<std::uint8_t> deflateStored(std::span<const std::uint8_t> input) {
    std::vector<std::uint8_t> out;
    out.reserve(input.size() + 5 * (input.size() / kMaxStoredBlock + 1));

    std::size_t offset = 0;
    while (true) {
        const std::size_t count = std::min(kMaxStoredBlock, input.size() - offset);
        const bool last = offset + count >= input.size();
        // BFINAL in the low bit, BTYPE = 00 (stored) in the next two bits; the
        // remaining five bits of the first byte are padding.
        appendByte(out, last ? 0x01 : 0x00);
        appendU16(out, static_cast<std::uint16_t>(count));
        appendU16(out, static_cast<std::uint16_t>(~static_cast<std::uint16_t>(count)));
        out.insert(out.end(), input.begin() + static_cast<std::ptrdiff_t>(offset),
                   input.begin() + static_cast<std::ptrdiff_t>(offset + count));
        offset += count;
        if (last) {
            break;
        }
    }
    return out;
}

} // namespace v8::storage
