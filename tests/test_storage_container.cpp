#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "v8/base/string_utils.h"
#include "v8/storage/bytes.h"
#include "v8/storage/container.h"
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

} // namespace

V8_TEST(container_reads_synthetic_v15) {
    checkBuiltContainer(15);
}

V8_TEST(container_reads_synthetic_v16) {
    checkBuiltContainer(16);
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
