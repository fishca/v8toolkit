#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>

#include "v8/storage/bytes.h"

namespace v8::storage::internal {

/// BLOB chain of the 8.3.8 root object: 256-byte chunks, the first six bytes of
/// a chunk hold the next chunk and the payload length (1cd-format.md §4.6).
inline constexpr std::size_t kBlobChunkSize = 256;
inline constexpr std::size_t kBlobChunkPayload = 250;

/// Number of chunks a payload occupies, rounded to whole chunks.
inline std::size_t chunkCount(std::size_t length) {
    return (length + kBlobChunkPayload - 1) / kBlobChunkPayload;
}

/// Reads a blob chain out of an object stream; `start` is a chunk index.
inline bool readBlobChain(std::span<const std::uint8_t> stream, std::uint32_t start,
                          std::vector<std::uint8_t>& out, std::u16string* error) {
    out.clear();
    std::uint32_t chunk = start;
    std::uint64_t guard = 0;
    while (chunk != 0) {
        if (++guard > 10'000'000) {
            if (error != nullptr) {
                *error = u"Цепочка BLOB зациклилась";
            }
            return false;
        }
        const std::uint64_t offset = static_cast<std::uint64_t>(chunk) * kBlobChunkSize;
        if (offset + kBlobChunkSize > stream.size()) {
            if (error != nullptr) {
                *error = u"Ссылка на BLOB-блок за пределами объекта";
            }
            return false;
        }
        const std::span<const std::uint8_t> record = stream.subspan(offset, kBlobChunkSize);
        const std::uint32_t next = ByteReader::u32At(record, 0);
        const std::uint32_t used = ByteReader::u16At(record, 4);
        if (used > kBlobChunkPayload) {
            if (error != nullptr) {
                *error = u"Блок BLOB содержит более 250 байт данных";
            }
            return false;
        }
        out.insert(out.end(), record.begin() + 6, record.begin() + 6 + used);
        chunk = next;
    }
    return true;
}

/// Writes a payload into a chain of already zeroed chunks starting at `first`.
inline void writeBlobChain(std::span<std::uint8_t> stream, std::uint32_t firstChunk,
                           std::span<const std::uint8_t> payload) {
    std::size_t offset = 0;
    std::uint32_t chunk = firstChunk;
    while (true) {
        const std::size_t used = std::min(kBlobChunkPayload, payload.size() - offset);
        const bool last = offset + used >= payload.size();
        std::span<std::uint8_t> record =
            stream.subspan(static_cast<std::size_t>(chunk) * kBlobChunkSize, kBlobChunkSize);
        ByteWriter::u32At(record, 0, last ? 0 : chunk + 1);
        ByteWriter::u16At(record, 4, static_cast<std::uint16_t>(used));
        std::memcpy(record.data() + 6, payload.data() + offset, used);
        if (last) {
            return;
        }
        offset += used;
        ++chunk;
    }
}

} // namespace v8::storage::internal
