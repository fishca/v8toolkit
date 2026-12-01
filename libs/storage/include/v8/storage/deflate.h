#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace v8::storage {

/// Builds a raw DEFLATE stream (RFC 1951) out of stored (uncompressed)
/// blocks.  `CONFIG` and `PARAMS` keep their payloads as raw DEFLATE, so
/// writing a file there needs the compression side, not just `inflateRaw`.
///
/// A stored stream is valid input for any inflater (zlib included) but is
/// bigger than the original bytes by five bytes per 64 KiB block; this is the
/// honest minimum until the project grows a real compressor (see ADR-0030).
std::vector<std::uint8_t> deflateStored(std::span<const std::uint8_t> input);

} // namespace v8::storage
