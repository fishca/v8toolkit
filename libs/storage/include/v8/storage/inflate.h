#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace v8::storage {

/// Maximum size this decoder will produce from one stream.  1C configuration
/// blobs are megabytes; the limit exists only to stop a corrupted or hostile
/// stream from exhausting memory.
inline constexpr std::size_t kDefaultInflateLimit = std::size_t{256} * 1024 * 1024;

/// Decompresses a raw DEFLATE stream (RFC 1951), without the zlib wrapper.
///
/// 1C containers store payload chunks exactly this way, so the reader calls
/// this function directly.  Returns nullopt on malformed input and, when
/// `error` is provided, describes the problem in user-facing Russian text.
std::optional<std::vector<std::uint8_t>> inflateRaw(std::span<const std::uint8_t> input,
                                                    std::size_t maxOutput,
                                                    std::u16string* error = nullptr);

/// Decompresses a zlib-wrapped stream (RFC 1950), i.e. with the two-byte
/// header and the trailing Adler-32 checksum.
std::optional<std::vector<std::uint8_t>> inflateZlib(std::span<const std::uint8_t> input,
                                                     std::size_t maxOutput,
                                                     std::u16string* error = nullptr);

/// Tries the zlib wrapper first and falls back to a raw stream.  Used where the
/// producer is not known in advance.
std::optional<std::vector<std::uint8_t>> inflateAuto(std::span<const std::uint8_t> input,
                                                     std::size_t maxOutput,
                                                     std::u16string* error = nullptr);

} // namespace v8::storage
