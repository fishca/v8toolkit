#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "v8/base/string_utils.h"
#include "v8/storage/bytes.h"
#include "v8/storage/container.h"
#include "v8/storage/container_writer.h"
#include "v8/storage/database.h"
#include "v8/storage/inflate.h"

#include "test_framework.h"

#include "container_builder.h"

namespace {

using namespace v8test;

std::unique_ptr<v8::storage::Container> openBuilt(int version) {
    std::u16string error;
    auto container = v8::storage::Container::fromBytes(
        ContainerBuilder::build(version, sampleElements()), &error);
    if (container == nullptr) {
        std::cerr << v8::base::toUtf8(error) << '\n';
    }
    return container;
}

void checkBuiltContainer(int version) {
    const auto container = openBuilt(version);
    CHECK(container != nullptr);
    if (container == nullptr) {
        return;
    }
    CHECK(container->info().format == (version == 16 ? v8::storage::ContainerFormat::Format16
                                                     : v8::storage::ContainerFormat::Format15));
    CHECK_EQ(container->info().base_offset, version == 16 ? kBase16 : 0);
    CHECK_EQ(container->info().page_size, 0x200u);
    CHECK_EQ(container->elements().size(), 5u);

    const auto* root = container->find(u"ROOT");
    CHECK(root != nullptr);
    if (root != nullptr) {
        CHECK_EQ(root->name, std::u16string(u"root"));
        CHECK(root->has_data);
        CHECK_EQ(root->creation_ticks, kTestTicks);
        std::vector<std::uint8_t> payload;
        bool compressed = true;
        std::u16string error;
        CHECK(container->readPayload(*root, payload, &compressed, &error));
        CHECK(!compressed);
        CHECK(payload == bytesOf("{2,01234567-89ab-cdef-0123-456789abcdef,}"));
        CHECK_EQ(v8::storage::Container::ticksToUnixMilliseconds(root->creation_ticks),
                 1704164645000LL);
    }

    const auto* versionElement = container->find(u"version");
    CHECK(versionElement != nullptr);
    if (versionElement != nullptr) {
        std::vector<std::uint8_t> payload;
        bool compressed = false;
        std::u16string error;
        CHECK(container->readPayload(*versionElement, payload, &compressed, &error));
        CHECK(compressed);
        CHECK(payload == bytesOf("{216,0,{80327,0}}"));
    }

    const auto* empty = container->find(u"empty");
    CHECK(empty != nullptr);
    if (empty != nullptr) {
        CHECK(!empty->has_data);
        std::vector<std::uint8_t> payload;
        std::u16string error;
        CHECK(container->readPayload(*empty, payload, nullptr, &error));
        CHECK(payload.empty());
    }

    const auto* chained = container->find(u"chained");
    CHECK(chained != nullptr);
    if (chained != nullptr) {
        const std::vector<std::uint8_t> compressed = storedDeflate(bytesOf(std::string(700, 'x')));
        CHECK_EQ(chained->data_size, static_cast<std::uint64_t>(compressed.size()));
        std::vector<std::uint8_t> payload;
        std::u16string error;
        CHECK(container->readPayload(*chained, payload, nullptr, &error));
        CHECK_EQ(payload.size(), 700u);
        CHECK(payload == bytesOf(std::string(700, 'x')));
    }
}

constexpr std::size_t kToc16DataOffset = static_cast<std::size_t>(kBase16 + 20 + 55);

std::uint32_t readU32AtRaw(const std::vector<std::uint8_t>& data, std::size_t offset) {
    return static_cast<std::uint32_t>(data[offset]) |
           (static_cast<std::uint32_t>(data[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(data[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(data[offset + 3]) << 24);
}

std::uint64_t readU64AtRaw(const std::vector<std::uint8_t>& data, std::size_t offset) {
    return static_cast<std::uint64_t>(readU32AtRaw(data, offset)) |
           (static_cast<std::uint64_t>(readU32AtRaw(data, offset + 4)) << 32);
}

/// Hex digits of a 1.6 block-header field; the writer follows the platform and
/// uses uppercase in 1.6 while the reader accepts either case.
std::uint64_t readHexAtRaw(const std::vector<std::uint8_t>& data, std::size_t offset,
                           std::size_t length) {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < length; ++i) {
        const char ch = static_cast<char>(data[offset + i]);
        std::uint64_t digit = 0;
        if (ch >= '0' && ch <= '9') {
            digit = static_cast<std::uint64_t>(ch - '0');
        } else if (ch >= 'a' && ch <= 'f') {
            digit = static_cast<std::uint64_t>(ch - 'a' + 10);
        } else if (ch >= 'A' && ch <= 'F') {
            digit = static_cast<std::uint64_t>(ch - 'A' + 10);
        }
        value = (value << 4) | digit;
    }
    return value;
}

struct RawBlockHeader16 {
    std::uint64_t dataSize = 0;
    std::uint64_t pageSize = 0;
    std::uint64_t next = 0;
};

RawBlockHeader16 block16At(const std::vector<std::uint8_t>& data, std::uint64_t address) {
    const std::size_t position = static_cast<std::size_t>(kBase16 + address);
    RawBlockHeader16 header;
    header.dataSize = readHexAtRaw(data, position + 2, 16);
    header.pageSize = readHexAtRaw(data, position + 19, 16);
    header.next = readHexAtRaw(data, position + 36, 16);
    return header;
}

std::u16string rawElementName(const std::vector<std::uint8_t>& data, std::size_t bodyOffset,
                               std::uint64_t bodySize) {
    std::u16string name;
    for (std::size_t offset = 20; offset + 1 < bodySize; offset += 2) {
        const auto unit = static_cast<char16_t>(
            static_cast<std::uint16_t>(data[bodyOffset + offset]) |
            (static_cast<std::uint16_t>(data[bodyOffset + offset + 1]) << 8));
        if (unit == 0) {
            break;
        }
        name.push_back(unit);
    }
    return name;
}

std::string upperHex(std::uint64_t value, int width) {
    std::string text = hexField(value, width);
    for (char& ch : text) {
        if (ch >= 'a' && ch <= 'f') {
            ch = static_cast<char>(ch - 'a' + 'A');
        }
    }
    return text;
}

} // namespace

V8_TEST(container_reads_synthetic_v15) {
    checkBuiltContainer(15);
}

V8_TEST(container_reads_synthetic_v16) {
    checkBuiltContainer(16);
}

// Builds a 1.6 container with every kind of element the writer supports and
// checks both the raw layout (prelude, base-relative addresses, block headers,
// padding) and the roundtrip through Container.
V8_TEST(container_builds_v16_roundtrip) {
    std::vector<std::uint8_t> large(200000);
    for (std::size_t i = 0; i < large.size(); ++i) {
        large[i] = static_cast<std::uint8_t>((i * 37 + i / 251) & 0xff);
    }
    struct Expected {
        std::u16string name;
        std::vector<std::uint8_t> payload;
        bool compress;
    };
    const std::vector<Expected> expected = {
        {u"root", bytesOf("{2,01234567-89ab-cdef-0123-456789abcdef,}"), false},
        {u"version", bytesOf("{216,0,{80327,0}}"), true},
        {u"binary", {0x00, 0x01, 0x02, 0x03, 0xFF, 0x10}, true},
        {u"empty", {}, true},
        {u"large", large, true},
        {u"plain", bytesOf(std::string(700, 'p')), false},
    };
    std::vector<v8::storage::ContainerWriteElement> elements;
    for (const Expected& item : expected) {
        elements.push_back({item.name, item.payload, item.compress});
    }

    std::u16string error;
    const std::vector<std::uint8_t> bytes =
        v8::storage::buildContainer(v8::storage::ContainerFormat::Format16, elements, &error);
    CHECK(!bytes.empty());
    CHECK(error.empty());
    if (bytes.empty()) {
        std::cerr << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(bytes.size() > kBase16 + 20 + 55);

    // The 0x1359-byte prelude is the platform's own 1.5 container stub:
    // five elements with `version` = {80316,0}, not a zero-filled placeholder.
    const std::vector<std::uint8_t> prelude(
        bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(kBase16));
    v8::storage::ContainerFormat preludeFormat = v8::storage::ContainerFormat::Unknown;
    CHECK(v8::storage::Container::looksLikeContainer(prelude, &preludeFormat));
    CHECK(preludeFormat == v8::storage::ContainerFormat::Format15);
    const auto preludeContainer = v8::storage::Container::fromBytes(prelude, &error);
    CHECK(preludeContainer != nullptr);
    if (preludeContainer != nullptr) {
        CHECK(preludeContainer->info().format == v8::storage::ContainerFormat::Format15);
        CHECK_EQ(preludeContainer->elements().size(), 5u);
        const auto* stubVersion = preludeContainer->find(u"version");
        CHECK(stubVersion != nullptr);
        if (stubVersion != nullptr) {
            std::vector<std::uint8_t> payload;
            CHECK(preludeContainer->readPayload(*stubVersion, payload, nullptr, &error));
            CHECK(payload == bytesOf("\xEF\xBB\xBF{\r\n{216,0,\r\n{80316,0}\r\n}\r\n}"));
        }
    }

    // 20-byte file header at the base, addresses below are relative to it.
    CHECK_EQ(readU64AtRaw(bytes, static_cast<std::size_t>(kBase16)), 0xffffffffffffffffULL);
    CHECK_EQ(readU32AtRaw(bytes, static_cast<std::size_t>(kBase16) + 8), 0x200u);
    CHECK_EQ(readU32AtRaw(bytes, static_cast<std::size_t>(kBase16) + 12),
             static_cast<std::uint32_t>(expected.size()));
    CHECK_EQ(readU32AtRaw(bytes, static_cast<std::size_t>(kBase16) + 16), 0u);

    const std::uint64_t tableSize = expected.size() * 24;
    const std::string tocHeader(
        bytes.begin() + static_cast<std::ptrdiff_t>(kBase16 + 20),
        bytes.begin() + static_cast<std::ptrdiff_t>(kBase16 + 20 + 55));
    CHECK_EQ(tocHeader, std::string("\r\n") + upperHex(tableSize, 16) + " " +
                            upperHex(tableSize, 16) + " " +
                            upperHex(0xffffffffffffffffULL, 16) + " \r\n");

    for (std::size_t i = 0; i < expected.size(); ++i) {
        const std::size_t entryOffset = kToc16DataOffset + i * 24;
        const std::uint64_t headerAddress = readU64AtRaw(bytes, entryOffset);
        const std::uint64_t dataAddress = readU64AtRaw(bytes, entryOffset + 8);
        CHECK_EQ(readU64AtRaw(bytes, entryOffset + 16), 0xffffffffffffffffULL);
        CHECK(headerAddress < bytes.size() - kBase16);

        const std::size_t headerPosition = static_cast<std::size_t>(kBase16 + headerAddress);
        CHECK(bytes[headerPosition] == '\r');
        CHECK(bytes[headerPosition + 1] == '\n');
        const RawBlockHeader16 headerBlock = block16At(bytes, headerAddress);
        CHECK_EQ(headerBlock.pageSize, headerBlock.dataSize);
        CHECK_EQ(headerBlock.next, 0xffffffffffffffffULL);
        CHECK_EQ(rawElementName(bytes, headerPosition + 55, headerBlock.dataSize), expected[i].name);

        std::uint64_t nextHeaderAddress = static_cast<std::uint64_t>(bytes.size()) - kBase16;
        if (expected[i].payload.empty()) {
            CHECK_EQ(dataAddress, 0xffffffffffffffffULL);
            nextHeaderAddress = headerAddress + 55 + headerBlock.dataSize;
        } else {
            const std::uint64_t expectedDataSize =
                expected[i].compress ? storedDeflate(expected[i].payload).size()
                                     : expected[i].payload.size();
            CHECK_EQ(dataAddress, headerAddress + 55 + headerBlock.dataSize);
            const RawBlockHeader16 dataBlock = block16At(bytes, dataAddress);
            CHECK_EQ(dataBlock.dataSize, expectedDataSize);
            CHECK_EQ(dataBlock.pageSize, std::max<std::uint64_t>(expectedDataSize, 512));
            CHECK_EQ(dataBlock.next, 0xffffffffffffffffULL);
            nextHeaderAddress = dataAddress + 55 + dataBlock.pageSize;
        }
        if (i + 1 < expected.size()) {
            CHECK_EQ(kBase16 + nextHeaderAddress,
                     kBase16 + readU64AtRaw(bytes, kToc16DataOffset + (i + 1) * 24));
        } else {
            CHECK_EQ(kBase16 + nextHeaderAddress, static_cast<std::uint64_t>(bytes.size()));
        }
    }

    v8::storage::ContainerFormat format = v8::storage::ContainerFormat::Unknown;
    CHECK(v8::storage::Container::looksLikeContainer(bytes, &format));
    CHECK(format == v8::storage::ContainerFormat::Format16);
    const auto container = v8::storage::Container::fromBytes(bytes, &error);
    CHECK(container != nullptr);
    if (container == nullptr) {
        std::cerr << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(container->info().format == v8::storage::ContainerFormat::Format16);
    CHECK_EQ(container->info().base_offset, kBase16);
    CHECK_EQ(container->info().page_size, 0x200u);
    CHECK_EQ(container->info().revision, static_cast<std::uint32_t>(expected.size()));
    CHECK_EQ(container->info().element_count, expected.size());
    CHECK_EQ(container->elements().size(), expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const v8::storage::ContainerElement* element = container->at(i);
        CHECK(element != nullptr);
        if (element == nullptr) {
            continue;
        }
        CHECK_EQ(element->name, expected[i].name);
        CHECK_EQ(element->header_address, readU64AtRaw(bytes, kToc16DataOffset + i * 24));
        std::vector<std::uint8_t> payload;
        if (expected[i].payload.empty()) {
            CHECK(!element->has_data);
            CHECK(container->readPayload(*element, payload, nullptr, &error));
            CHECK(payload.empty());
        } else {
            bool compressed = false;
            CHECK(element->has_data);
            CHECK(container->readPayload(*element, payload, &compressed, &error));
            CHECK_EQ(compressed, expected[i].compress);
            CHECK(payload == expected[i].payload);
            CHECK_EQ(element->data_size,
                     expected[i].compress ? storedDeflate(expected[i].payload).size()
                                          : expected[i].payload.size());
        }
    }
}

V8_TEST(container_builds_v16_with_only_empty_elements) {
    const std::vector<v8::storage::ContainerWriteElement> elements = {
        {u"empty-a", {}, true},
        {u"empty-b", {}, false},
    };
    std::u16string error;
    const std::vector<std::uint8_t> bytes =
        v8::storage::buildContainer(v8::storage::ContainerFormat::Format16, elements, &error);
    CHECK(!bytes.empty());
    if (bytes.empty()) {
        return;
    }
    CHECK_EQ(readU64AtRaw(bytes, kToc16DataOffset + 8), 0xffffffffffffffffULL);
    CHECK_EQ(readU64AtRaw(bytes, kToc16DataOffset + 24 + 8), 0xffffffffffffffffULL);
    const auto container = v8::storage::Container::fromBytes(bytes, &error);
    CHECK(container != nullptr);
    if (container == nullptr) {
        return;
    }
    CHECK_EQ(container->elements().size(), 2u);
    for (const v8::storage::ContainerElement& element : container->elements()) {
        CHECK(!element.has_data);
        std::vector<std::uint8_t> payload;
        CHECK(container->readPayload(element, payload, nullptr, &error));
        CHECK(payload.empty());
    }
    CHECK(container->find(u"empty-a") != nullptr);
    CHECK(container->find(u"empty-b") != nullptr);
}

V8_TEST(container_builds_rejects_unknown_format_and_duplicates) {
    std::u16string error;
    const std::vector<v8::storage::ContainerWriteElement> single = {{u"x", {1, 2}, false}};
    CHECK(v8::storage::buildContainer(v8::storage::ContainerFormat::Unknown, single, &error).empty());
    CHECK(!error.empty());

    error.clear();
    const std::vector<v8::storage::ContainerWriteElement> duplicates = {
        {u"x", {1}, false}, {u"x", {2}, true}};
    CHECK(v8::storage::buildContainer(v8::storage::ContainerFormat::Format16, duplicates, &error)
              .empty());
    CHECK(!error.empty());
}

// The 1.5 layout must stay byte-for-byte where it was: no prelude, 16-byte
// header with the historical revision 1, lowercase 8-digit block headers.
V8_TEST(container_builds_v15_layout_unchanged) {
    const std::vector<v8::storage::ContainerWriteElement> elements = {
        {u"root", bytesOf("{1,}"), false},
        {u"version", bytesOf("{216,0,{80315,0}}"), true},
    };
    std::u16string error;
    const std::vector<std::uint8_t> bytes =
        v8::storage::buildContainer(v8::storage::ContainerFormat::Format15, elements, &error);
    CHECK(!bytes.empty());
    if (bytes.empty()) {
        return;
    }
    CHECK(bytes.size() > 16 + 31);
    CHECK_EQ(readU32AtRaw(bytes, 0), 0x7fffffffu);
    CHECK_EQ(readU32AtRaw(bytes, 4), 0x200u);
    CHECK_EQ(readU32AtRaw(bytes, 8), 1u);
    CHECK_EQ(readU32AtRaw(bytes, 12), 0u);
    const std::string tocHeader(bytes.begin() + 16, bytes.begin() + 16 + 31);
    CHECK_EQ(tocHeader, std::string("\r\n") + hexField(24, 8) + " " + hexField(24, 8) + " " +
                            hexField(0x7fffffffULL, 8) + " \r\n");

    v8::storage::ContainerFormat format = v8::storage::ContainerFormat::Unknown;
    CHECK(v8::storage::Container::looksLikeContainer(bytes, &format));
    CHECK(format == v8::storage::ContainerFormat::Format15);
    const auto container = v8::storage::Container::fromBytes(bytes, &error);
    CHECK(container != nullptr);
    if (container == nullptr) {
        return;
    }
    CHECK(container->info().format == v8::storage::ContainerFormat::Format15);
    CHECK_EQ(container->info().base_offset, 0u);
    CHECK_EQ(container->info().revision, 1u);
    CHECK_EQ(container->elements().size(), 2u);
    const auto* root = container->find(u"root");
    const auto* version = container->find(u"version");
    CHECK(root != nullptr);
    CHECK(version != nullptr);
    if (root != nullptr && version != nullptr) {
        std::vector<std::uint8_t> payload;
        bool compressed = true;
        CHECK(container->readPayload(*root, payload, &compressed, &error));
        CHECK(!compressed);
        CHECK(payload == bytesOf("{1,}"));
        CHECK(container->readPayload(*version, payload, &compressed, &error));
        CHECK(compressed);
        CHECK(payload == bytesOf("{216,0,{80315,0}}"));
    }
}

// Optional differential check against a real 1.6 file: the built prelude must
// be byte-identical to the one the platform wrote. Run with
// V8TOOLKIT_CF16_FIXTURE set to a genuine 1.6 `.cf`.
V8_TEST(container_builds_v16_prefix_matches_real_fixture_when_available) {
    const std::string path = envValue("V8TOOLKIT_CF16_FIXTURE");
    if (path.empty()) {
        return; // no external fixture configured
    }
    std::u16string error;
    const auto real = v8::storage::Container::open(std::filesystem::path(path), &error);
    CHECK(real != nullptr);
    if (real == nullptr) {
        std::cerr << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(real->info().format == v8::storage::ContainerFormat::Format16);
    CHECK_EQ(real->info().base_offset, kBase16);
    CHECK(!real->elements().empty());

    std::ifstream stream(std::filesystem::path(path), std::ios::binary);
    CHECK(static_cast<bool>(stream));
    if (!stream) {
        return;
    }
    const std::vector<std::uint8_t> fixture((std::istreambuf_iterator<char>(stream)),
                                            std::istreambuf_iterator<char>());
    CHECK(fixture.size() > kBase16);
    if (fixture.size() <= kBase16) {
        return;
    }
    const std::vector<std::uint8_t> built = v8::storage::buildContainer(
        v8::storage::ContainerFormat::Format16,
        {{u"root", bytesOf("{2,}"), false}}, &error);
    CHECK(built.size() > kBase16);
    if (built.size() <= kBase16) {
        return;
    }
    CHECK(std::equal(built.begin(), built.begin() + static_cast<std::ptrdiff_t>(kBase16),
                     fixture.begin()));
}

V8_TEST(container_reads_nested_container) {
    std::u16string error;
    const std::vector<std::uint8_t> inner =
        ContainerBuilder::build(15, {{u"root", bytesOf("{1,}"), false, 0}});
    auto outer = v8::storage::Container::fromBytes(
        ContainerBuilder::build(16, {{u"nested", inner, true, 0}}), &error);
    CHECK(outer != nullptr);
    if (outer == nullptr) {
        return;
    }
    const auto* element = outer->find(u"nested");
    CHECK(element != nullptr);
    if (element == nullptr) {
        return;
    }
    const auto nested = outer->openNested(*element, &error);
    CHECK(nested != nullptr);
    if (nested != nullptr) {
        CHECK(nested->info().format == v8::storage::ContainerFormat::Format15);
        CHECK(nested->find(u"root") != nullptr);
    }
}

V8_TEST(container_reads_compressed_cfu) {
    const std::vector<std::uint8_t> inner = ContainerBuilder::build(15, sampleElements());
    const std::vector<std::uint8_t> cfu = storedDeflate(inner);
    std::u16string error;
    const auto container = v8::storage::Container::fromBytes(cfu, &error);
    CHECK(container != nullptr);
    if (container == nullptr) {
        std::cerr << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(container->info().format == v8::storage::ContainerFormat::Format15);
    CHECK_EQ(container->elements().size(), 5u);
    CHECK(container->find(u"root") != nullptr);
}

V8_TEST(container_detects_block_cycle) {
    std::vector<std::uint8_t> data =
        ContainerBuilder::build(15, {{u"chain", bytesOf(std::string(700, 'x')), true, 64}});

    constexpr std::size_t kTocData = 16 + 31;
    const auto readU32At = [&](std::size_t offset) {
        return static_cast<std::uint32_t>(data[offset]) |
               (static_cast<std::uint32_t>(data[offset + 1]) << 8) |
               (static_cast<std::uint32_t>(data[offset + 2]) << 16) |
               (static_cast<std::uint32_t>(data[offset + 3]) << 24);
    };
    const std::size_t dataAddress = readU32At(kTocData + 4);
    const std::string self = hexField(dataAddress, 8);
    std::memcpy(data.data() + dataAddress + 20, self.data(), self.size());

    std::u16string error;
    const auto container = v8::storage::Container::fromBytes(std::move(data), &error);
    CHECK(container != nullptr);
    if (container == nullptr) {
        return;
    }
    const auto* element = container->find(u"chain");
    CHECK(element != nullptr);
    if (element == nullptr) {
        return;
    }
    std::vector<std::uint8_t> payload;
    CHECK(!container->readPayload(*element, payload, nullptr, &error));
    CHECK(error.find(u"цикл") != std::u16string::npos);
}

V8_TEST(container_detects_signature) {
    const std::vector<std::uint8_t> v15 = ContainerBuilder::build(15, sampleElements());
    const std::vector<std::uint8_t> v16 = ContainerBuilder::build(16, sampleElements());
    const std::vector<std::uint8_t> text = bytesOf("обычный текст");
    const std::vector<std::uint8_t> empty;
    v8::storage::ContainerFormat format = v8::storage::ContainerFormat::Unknown;
    CHECK(v8::storage::Container::looksLikeContainer(v15, &format));
    CHECK(format == v8::storage::ContainerFormat::Format15);
    CHECK(v8::storage::Container::looksLikeContainer(v16, &format));
    CHECK(format == v8::storage::ContainerFormat::Format16);
    CHECK(!v8::storage::Container::looksLikeContainer(text));
    CHECK(!v8::storage::Container::looksLikeContainer(empty));
}

V8_TEST(container_rejects_corrupt_catalog) {
    std::vector<std::uint8_t> data = ContainerBuilder::build(15, sampleElements());
    data[16] = 'X'; // the catalog block header must start with \r\n
    std::u16string error;
    CHECK(v8::storage::Container::fromBytes(std::move(data), &error) == nullptr);
    CHECK(!error.empty());
}

V8_TEST(container_rejects_truncated_block) {
    std::vector<std::uint8_t> data = ContainerBuilder::build(15, sampleElements());
    data.resize(16 + 10); // cut the catalog block header in half
    std::u16string error;
    CHECK(v8::storage::Container::fromBytes(std::move(data), &error) == nullptr);
    CHECK(!error.empty());
}

V8_TEST(container_decompresses_stored_deflate) {
    const std::vector<std::uint8_t> input = bytesOf("hello, 1C");
    const std::vector<std::uint8_t> compressed = storedDeflate(input);
    const auto inflated = v8::storage::inflateRaw(compressed, 1024, nullptr);
    CHECK(inflated.has_value());
    if (inflated.has_value()) {
        CHECK(*inflated == input);
    }
}

V8_TEST(container_reads_real_cf_fixture_when_available) {
    const std::string path = envValue("V8TOOLKIT_CF_FIXTURE");
    if (path.empty()) {
        return; // no external fixture configured
    }
    std::u16string error;
    const auto container = v8::storage::Container::open(std::filesystem::path(path), &error);
    CHECK(container != nullptr);
    if (container == nullptr) {
        std::cerr << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(container->info().format == v8::storage::ContainerFormat::Format15);
    CHECK_EQ(container->elements().size(), 478u);
    const auto* first = container->find(u"009d5536-bf91-46e1-83dc-d2883e9f8bc8");
    CHECK(first != nullptr);
    if (first != nullptr) {
        std::vector<std::uint8_t> payload;
        CHECK(container->readPayload(*first, payload, nullptr, &error));
        CHECK_EQ(payload.size(), 552u);
        CHECK(payload.size() >= 6);
        if (payload.size() >= 6) {
            CHECK_EQ(payload[0], 0xEFu);
            CHECK_EQ(payload[1], 0xBBu);
            CHECK_EQ(payload[2], 0xBFu);
            CHECK_EQ(payload[3], '{');
        }
    }
}

V8_TEST(onecd_config_blob_contains_container_or_text) {
    const std::string path = envValue("V8TOOLKIT_1CD_FIXTURE");
    if (path.empty()) {
        return; // no external fixture configured
    }
    std::u16string error;
    const auto database = v8::storage::Database::open(std::filesystem::path(path), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        std::cerr << v8::base::toUtf8(error) << '\n';
        return;
    }
    const v8::storage::Table* config = database->findTable(u"CONFIG");
    CHECK(config != nullptr);
    if (config == nullptr) {
        return;
    }

    int filenameIndex = -1;
    int dataIndex = -1;
    for (std::size_t i = 0; i < config->fields().size(); ++i) {
        if (v8::base::equalsIgnoreCase(config->fields()[i].name, u"FILENAME")) {
            filenameIndex = static_cast<int>(i);
        }
        if (v8::base::equalsIgnoreCase(config->fields()[i].name, u"BINARYDATA")) {
            dataIndex = static_cast<int>(i);
        }
    }
    CHECK(filenameIndex >= 0);
    CHECK(dataIndex >= 0);
    if (filenameIndex < 0 || dataIndex < 0) {
        return;
    }

    std::size_t live = 0;
    std::size_t texts = 0;
    std::size_t containers = 0;
    std::vector<std::uint8_t> firstText;
    for (std::uint32_t index = 0; index < config->recordCount(); ++index) {
        v8::storage::Record record;
        CHECK(config->readRecord(index, record, &error));
        if (record.deleted) {
            continue;
        }
        ++live;
        const std::vector<std::uint8_t> blob = [&] {
            std::vector<std::uint8_t> bytes;
            const v8::storage::Value& value = record.values[static_cast<std::size_t>(dataIndex)];
            CHECK(value.kind == v8::storage::ValueKind::Image ||
                  value.kind == v8::storage::ValueKind::Text);
            CHECK(config->readBlob(value.blob, bytes, &error));
            return bytes;
        }();
        const auto payload = v8::storage::inflateRaw(blob, 512 * 1024 * 1024, nullptr);
        CHECK(payload.has_value());
        if (!payload.has_value()) {
            continue;
        }
        if (v8::storage::Container::looksLikeContainer(*payload)) {
            ++containers;
        } else if (!payload->empty()) {
            ++texts;
            if (firstText.empty()) {
                firstText = *payload;
            }
        }
    }
    CHECK_EQ(live, std::size_t{478});
    CHECK(texts > 0);
    CHECK(containers > 0);
    CHECK(!firstText.empty());
}
