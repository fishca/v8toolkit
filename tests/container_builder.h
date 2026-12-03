#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace v8test {

constexpr std::uint64_t kBase16 = 0x1359;
constexpr std::uint64_t kUnitsToUnixEpoch = 621355968000000ULL;
constexpr std::uint64_t kTestTicks = kUnitsToUnixEpoch + 17041646450000ULL;

inline std::string envValue(const char* name) {
#if defined(_MSC_VER)
    char* buffer = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&buffer, &size, name) == 0 && buffer != nullptr) {
        const std::string value(buffer);
        std::free(buffer);
        return value;
    }
    return {};
#else
    const char* value = std::getenv(name);
    return value == nullptr ? std::string() : std::string(value);
#endif
}

inline void appendU16(std::vector<std::uint8_t>& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
}

inline void appendU32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

inline void appendU64(std::vector<std::uint8_t>& out, std::uint64_t value) {
    appendU32(out, static_cast<std::uint32_t>(value));
    appendU32(out, static_cast<std::uint32_t>(value >> 32));
}

inline void appendText(std::vector<std::uint8_t>& out, std::string_view text) {
    out.insert(out.end(), text.begin(), text.end());
}

inline std::string hexField(std::uint64_t value, int width) {
    std::ostringstream stream;
    stream << std::hex << std::setfill('0') << std::setw(width) << value;
    std::string text = stream.str();
    if (static_cast<int>(text.size()) > width) {
        text = text.substr(text.size() - static_cast<std::size_t>(width));
    }
    return text;
}

inline std::vector<std::uint8_t> blockHeader(int version, std::uint64_t data_size,
                                             std::uint64_t page_size, std::uint64_t next_address) {
    const int width = version == 16 ? 16 : 8;
    std::vector<std::uint8_t> header;
    header.reserve(static_cast<std::size_t>(width * 3 + 10));
    appendText(header, "\r\n");
    appendText(header, hexField(data_size, width));
    header.push_back(' ');
    appendText(header, hexField(page_size, width));
    header.push_back(' ');
    appendText(header, hexField(next_address, width));
    header.push_back(' ');
    appendText(header, "\r\n");
    return header;
}

inline std::vector<std::uint8_t> elementHeader(std::u16string_view name) {
    std::vector<std::uint8_t> header;
    appendU64(header, kTestTicks);
    appendU64(header, kTestTicks);
    appendU32(header, 0);
    for (const char16_t ch : name) {
        appendU16(header, static_cast<std::uint16_t>(ch));
    }
    appendU16(header, 0);
    return header;
}

/// Valid raw DEFLATE stream made of uncompressed (stored) blocks.  Lets the
/// tests exercise decompression without a compressor dependency.
inline std::vector<std::uint8_t> storedDeflate(std::span<const std::uint8_t> input) {
    std::vector<std::uint8_t> out;
    std::size_t offset = 0;
    do {
        const std::size_t chunk = std::min<std::size_t>(input.size() - offset, 65535);
        const bool last = offset + chunk >= input.size();
        out.push_back(last ? 0x01 : 0x00);
        appendU16(out, static_cast<std::uint16_t>(chunk));
        appendU16(out, static_cast<std::uint16_t>(~chunk));
        out.insert(out.end(), input.begin() + static_cast<std::ptrdiff_t>(offset),
                   input.begin() + static_cast<std::ptrdiff_t>(offset + chunk));
        offset += chunk;
        if (chunk == 0) {
            break;
        }
    } while (offset < input.size());
    return out;
}

inline std::vector<std::uint8_t> bytesOf(std::string_view text) {
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

struct TestElement {
    std::u16string name;
    std::vector<std::uint8_t> payload;
    bool compress = true;
    /// Non-zero splits the payload into a chain of blocks of this size.
    std::uint64_t pageSize = 0;
};

inline void appendBytes(std::vector<std::uint8_t>& out, const std::vector<std::uint8_t>& bytes) {
    out.insert(out.end(), bytes.begin(), bytes.end());
}

/// Builds a synthetic 1C:V8 container of the requested version.
class ContainerBuilder {
public:
    static std::vector<std::uint8_t> build(int version, const std::vector<TestElement>& elements) {
        const std::uint64_t base = version == 16 ? kBase16 : 0;
        const std::uint64_t header_size = version == 16 ? 55 : 31;
        const std::uint64_t undefined = version == 16 ? 0xffffffffffffffffULL : 0x7fffffffULL;
        const std::uint64_t entry_size = version == 16 ? 24 : 12;

        std::vector<std::uint8_t> document(static_cast<std::size_t>(base), 0);
        appendU32(document, 0xFFFFFF7F);
        if (version == 16) {
            appendU32(document, 0);
            appendU32(document, 0x200);
            appendU32(document, 0);
            appendU32(document, 0);
        } else {
            appendU32(document, 0x200);
            appendU32(document, 0);
            appendU32(document, 0);
        }

        std::vector<std::uint8_t> toc(static_cast<std::size_t>(elements.size() * entry_size), 0);
        appendBytes(document, blockHeader(version, toc.size(), toc.size(), undefined));
        const std::size_t toc_data_offset = document.size();
        appendBytes(document, toc);

        struct Entry {
            std::uint64_t header = 0;
            std::uint64_t data = 0;
            bool has_data = false;
        };
        std::vector<Entry> entries;
        entries.reserve(elements.size());

        for (const TestElement& element : elements) {
            Entry entry;
            const std::vector<std::uint8_t> header = elementHeader(element.name);
            entry.header = document.size() - base;
            appendBytes(document, blockHeader(version, header.size(), header.size(), undefined));
            appendBytes(document, header);

            std::vector<std::uint8_t> payload = element.payload;
            if (element.compress && !payload.empty()) {
                payload = storedDeflate(payload);
            }

            if (!payload.empty()) {
                entry.has_data = true;
                if (element.pageSize > 0 && payload.size() > element.pageSize) {
                    entry.data = document.size() - base;
                    std::size_t offset = 0;
                    while (offset < payload.size()) {
                        const std::size_t chunk = static_cast<std::size_t>(
                            std::min<std::uint64_t>(element.pageSize, payload.size() - offset));
                        const std::uint64_t block_address = document.size() - base;
                        const bool has_next = offset + chunk < payload.size();
                        const std::uint64_t next =
                            has_next ? block_address + header_size + chunk : undefined;
                        appendBytes(document, blockHeader(version, payload.size(), chunk, next));
                        document.insert(
                            document.end(), payload.begin() + static_cast<std::ptrdiff_t>(offset),
                            payload.begin() + static_cast<std::ptrdiff_t>(offset + chunk));
                        offset += chunk;
                    }
                } else {
                    entry.data = document.size() - base;
                    appendBytes(document,
                                blockHeader(version, payload.size(), payload.size(), undefined));
                    appendBytes(document, payload);
                }
            }
            entries.push_back(entry);
        }

        for (std::size_t i = 0; i < entries.size(); ++i) {
            const std::size_t offset = toc_data_offset + i * static_cast<std::size_t>(entry_size);
            std::vector<std::uint8_t> entry_bytes;
            if (version == 16) {
                appendU64(entry_bytes, entries[i].header);
                appendU64(entry_bytes, entries[i].has_data ? entries[i].data : undefined);
                appendU64(entry_bytes, undefined);
            } else {
                appendU32(entry_bytes, static_cast<std::uint32_t>(entries[i].header));
                appendU32(entry_bytes, entries[i].has_data
                                           ? static_cast<std::uint32_t>(entries[i].data)
                                           : static_cast<std::uint32_t>(undefined));
                appendU32(entry_bytes, static_cast<std::uint32_t>(undefined));
            }
            std::memcpy(document.data() + offset, entry_bytes.data(), entry_bytes.size());
        }
        return document;
    }
};

inline std::vector<TestElement> sampleElements() {
    return {
        {u"root", bytesOf("{2,01234567-89ab-cdef-0123-456789abcdef,}"), false, 0},
        {u"version", bytesOf("{216,0,{80327,0}}"), true, 0},
        {u"binary", {0x00, 0x01, 0x02, 0x03, 0xFF, 0x10}, true, 0},
        {u"empty", {}, true, 0},
        {u"chained", bytesOf(std::string(700, 'x')), true, 64},
    };
}

} // namespace v8test
