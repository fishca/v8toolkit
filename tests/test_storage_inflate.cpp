#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "v8/storage/inflate.h"

#include "test_framework.h"

namespace {

std::string toNarrow(const std::vector<std::uint8_t>& bytes) {
    return std::string(bytes.begin(), bytes.end());
}

std::vector<std::uint8_t> repeat(char ch, std::size_t count) {
    return std::vector<std::uint8_t>(count, static_cast<std::uint8_t>(ch));
}

// Raw DEFLATE of "Hello, 1CD! Hello, 1CD!" produced by python zlib (level 9).
const std::uint8_t kRawHello[] = {0xF3, 0x48, 0xCD, 0xC9, 0xC9, 0xD7, 0x51,
                                  0x30, 0x74, 0x76, 0x51, 0x54, 0xF0, 0x40,
                                  0xB0, 0x01};

// Raw DEFLATE of "Hello, 1CD! " repeated 40 times (fixed Huffman block).
const std::uint8_t kRawRepetitive[] = {0xF3, 0x48, 0xCD, 0xC9, 0xC9, 0xD7, 0x51,
                                       0x30, 0x74, 0x76, 0x51, 0x54, 0xF0, 0x18,
                                       0x65, 0x0F, 0x3B, 0x36, 0x00};

// zlib wrapper of "Hello, 1CD! Hello, 1CD!".
const std::uint8_t kZlibHello[] = {0x78, 0xDA, 0xF3, 0x48, 0xCD, 0xC9, 0xC9, 0xD7,
                                   0x51, 0x30, 0x74, 0x76, 0x51, 0x54, 0xF0, 0x40,
                                   0xB0, 0x01, 0x50, 0xFD, 0x06, 0x53};

// zlib wrapper of "v8toolkit storage tests: " repeated 200 times (5000 bytes).
const std::uint8_t kZlibLong[] = {
    0x78, 0xDA, 0xED, 0xC9, 0xC1, 0x09, 0x80, 0x30, 0x0C, 0x00, 0xC0, 0x55,
    0x32, 0x46, 0x71, 0x1B, 0x1F, 0xA5, 0x88, 0x42, 0xC0, 0x84, 0xCE, 0xEF,
    0x12, 0x3E, 0xEF, 0xBE, 0xB7, 0x47, 0x67, 0x3E, 0xF7, 0xD5, 0x51, 0x9D,
    0xEF, 0xB9, 0x66, 0xF4, 0xAC, 0xAE, 0x23, 0xB6, 0x10, 0x42, 0x08, 0x21,
    0x84, 0x10, 0x42, 0x08, 0x21, 0x84, 0x10, 0xE2, 0xAF, 0xF8, 0x00, 0x05,
    0xE6, 0x64, 0x9A};

} // namespace

V8_TEST(inflateRaw_fixed_huffman_block) {
    const std::span<const std::uint8_t> input(kRawHello, sizeof(kRawHello));
    const auto result = v8::storage::inflateRaw(input, v8::storage::kDefaultInflateLimit);
    CHECK(result.has_value());
    if (result) {
        CHECK_EQ(toNarrow(*result), std::string("Hello, 1CD! Hello, 1CD!"));
    }
}

V8_TEST(inflateRaw_repetitive_text) {
    const std::span<const std::uint8_t> input(kRawRepetitive, sizeof(kRawRepetitive));
    const auto result = v8::storage::inflateRaw(input, v8::storage::kDefaultInflateLimit);
    CHECK(result.has_value());
    if (result) {
        std::string expected;
        for (int i = 0; i < 40; ++i) {
            expected += "Hello, 1CD! ";
        }
        CHECK_EQ(toNarrow(*result), expected);
    }
}

V8_TEST(inflateRaw_stored_block) {
    // Stored block: BFINAL/BTYPE=00, padded to a byte, LEN, NLEN, then raw data.
    std::vector<std::uint8_t> input = {0x01, 0xBC, 0x02, 0x43, 0xFD};
    const std::vector<std::uint8_t> payload = repeat('A', 700);
    input.insert(input.end(), payload.begin(), payload.end());

    const auto result = v8::storage::inflateRaw(input, v8::storage::kDefaultInflateLimit);
    CHECK(result.has_value());
    if (result) {
        CHECK_EQ(*result, payload);
    }
}

V8_TEST(inflateRaw_empty_stream) {
    const std::uint8_t input[] = {0x03, 0x00};
    const auto result = v8::storage::inflateRaw(input, v8::storage::kDefaultInflateLimit);
    CHECK(result.has_value());
    if (result) {
        CHECK(result->empty());
    }
}

V8_TEST(inflateZlib_long_stream) {
    const std::span<const std::uint8_t> input(kZlibLong, sizeof(kZlibLong));
    const auto result = v8::storage::inflateZlib(input, v8::storage::kDefaultInflateLimit);
    CHECK(result.has_value());
    if (result) {
        std::string expected;
        for (int i = 0; i < 200; ++i) {
            expected += "v8toolkit storage tests: ";
        }
        CHECK_EQ(result->size(), expected.size());
        CHECK_EQ(toNarrow(*result), expected);
    }
}

V8_TEST(inflateZlib_verifies_checksum) {
    std::vector<std::uint8_t> input(kZlibHello, kZlibHello + sizeof(kZlibHello));
    input.back() ^= 0xFF;
    std::u16string error;
    const auto result = v8::storage::inflateZlib(input, v8::storage::kDefaultInflateLimit, &error);
    CHECK(!result.has_value());
    CHECK(!error.empty());
}

V8_TEST(inflateAuto_accepts_both_wrappers) {
    const std::span<const std::uint8_t> zlibInput(kZlibHello, sizeof(kZlibHello));
    const auto fromZlib = v8::storage::inflateAuto(zlibInput, v8::storage::kDefaultInflateLimit);
    CHECK(fromZlib.has_value());

    const std::span<const std::uint8_t> rawInput(kRawHello, sizeof(kRawHello));
    const auto fromRaw = v8::storage::inflateAuto(rawInput, v8::storage::kDefaultInflateLimit);
    CHECK(fromRaw.has_value());
    if (fromZlib && fromRaw) {
        CHECK_EQ(*fromZlib, *fromRaw);
    }
}

V8_TEST(inflateRaw_respects_output_limit) {
    const std::span<const std::uint8_t> input(kZlibLong, sizeof(kZlibLong));
    std::u16string error;
    const auto result = v8::storage::inflateZlib(input, 100, &error);
    CHECK(!result.has_value());
    CHECK(!error.empty());
}

V8_TEST(inflateRaw_rejects_truncated_stream) {
    const std::span<const std::uint8_t> input(kRawHello, 3);
    std::u16string error;
    const auto result = v8::storage::inflateRaw(input, v8::storage::kDefaultInflateLimit, &error);
    CHECK(!result.has_value());
    CHECK(!error.empty());
}
