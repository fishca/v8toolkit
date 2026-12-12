#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "v8/base/string_utils.h"
#include "v8/metadata/cf_catalog.h"
#include "v8/metadata/cf_configuration.h"
#include "v8/metadata/cf_text.h"
#include "v8/metadata/object_view.h"
#include "v8/storage/container.h"

#include "container_builder.h"
#include "test_framework.h"

namespace {

std::vector<std::uint8_t> utf16LeBytes(std::u16string_view text, bool bom) {
    std::vector<std::uint8_t> bytes;
    if (bom) {
        bytes.push_back(0xFF);
        bytes.push_back(0xFE);
    }
    for (const char16_t ch : text) {
        bytes.push_back(static_cast<std::uint8_t>(ch & 0xFF));
        bytes.push_back(static_cast<std::uint8_t>(ch >> 8));
    }
    return bytes;
}

std::vector<std::uint8_t> textBytes(std::u16string_view text) {
    const std::string utf8 = v8::base::toUtf8(text);
    return std::vector<std::uint8_t>(utf8.begin(), utf8.end());
}

/// A root module as 8.3 stores it: a nested container with `info` and
/// `text` files, the text being UTF-8 with a BOM.
std::vector<std::uint8_t> nestedModuleContainer(std::u16string_view text) {
    std::vector<std::uint8_t> bytes = {0xEF, 0xBB, 0xBF};
    const std::vector<std::uint8_t> utf8 = textBytes(text);
    bytes.insert(bytes.end(), utf8.begin(), utf8.end());
    return v8test::ContainerBuilder::build(
        15, {{u"info", v8test::bytesOf("0,0"), true, 0}, {u"text", bytes, true, 0}});
}

/// Writes a synthetic container into the temporary directory so that Reader
/// can open it by path, and removes the file right after the container has
/// been read into memory.
std::unique_ptr<v8::metadata::cf::Reader>
openSynthetic(std::string_view extension, const std::vector<v8test::TestElement>& elements) {
    const std::vector<std::uint8_t> bytes = v8test::ContainerBuilder::build(15, elements);

    static int counter = 0;
    const std::string name =
        "v8toolkit-metadata-test-" + std::to_string(++counter) + std::string(extension);
    const std::vector<std::filesystem::path> candidates = {
        std::filesystem::temp_directory_path() / name,
        std::filesystem::current_path() / name,
    };

    std::filesystem::path path;
    for (const std::filesystem::path& candidate : candidates) {
        std::ofstream stream(candidate, std::ios::binary | std::ios::trunc);
        stream.write(reinterpret_cast<const char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
        stream.flush();
        if (stream.good() && std::filesystem::exists(candidate)) {
            path = candidate;
            break;
        }
    }
    if (path.empty()) {
        std::cerr << "failed to write a synthetic container\n";
        return nullptr;
    }

    std::u16string error;
    auto reader = v8::metadata::cf::Reader::open(path, &error);
    if (reader == nullptr) {
        std::cerr << "Reader::open failed: " << v8::base::toUtf8(error) << '\n';
    }
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    return reader;
}

// Identifiers used by the synthetic configuration below.
constexpr char16_t kRootGuid[] = u"11111111-1111-1111-1111-111111111111";
constexpr char16_t kCatalogGuid[] = u"22222222-2222-2222-2222-222222222222";
constexpr char16_t kWarehouseGuid[] = u"33333333-3333-3333-3333-333333333333";
constexpr char16_t kDocumentGuid[] = u"44444444-4444-4444-4444-444444444444";
constexpr char16_t kPriceGuid[] = u"55555555-5555-5555-5555-555555555555";
constexpr char16_t kRowsGuid[] = u"66666666-6666-6666-6666-666666666666";
constexpr char16_t kQuantityGuid[] = u"77777777-7777-7777-7777-777777777777";
constexpr char16_t kFormGuid[] = u"88888888-8888-8888-8888-888888888888";
constexpr char16_t kCommonModuleGuid[] = u"90909090-9090-4090-8090-909090909090";
constexpr char16_t kMultiLineGuid[] = u"bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
constexpr char16_t kPlainGuid[] = u"cccccccc-cccc-4ccc-8ccc-cccccccccccc";
/// Identity of the configuration object, which names the root module elements
/// and differs from the `root` element GUID in real bases.
constexpr char16_t kObjectGuid[] = u"aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";

std::u16string descriptor(std::u16string_view guid, std::u16string_view name,
                          std::u16string_view synonym) {
    return u"{1,{0,0," + std::u16string(guid) + u"},\"" + std::u16string(name) + u"\",{\"ru\",\"" +
           std::u16string(synonym) + u"\"},\"\"}";
}

std::u16string entryTable(std::u16string_view tableGuid, const std::u16string& item) {
    return u"{" + std::u16string(tableGuid) + u",1," + item + u"}";
}

std::u16string referenceTable(std::u16string_view tableGuid, std::u16string_view guid) {
    return u"{" + std::u16string(tableGuid) + u",1,\"" + std::u16string(guid) + u"\"}";
}

/// Запись свойства реквизита так, как её пишет платформа (вид 27): после
/// подсказки идут маска, «Многострочный» (восьмое поле), два маркера `{"U"}`,
/// GUID, вид и «Проверка заполнения» (четырнадцатое), затем пределы, признак
/// «Расширенное редактирование» (восемнадцатое) и формат значения.  Раскладка
/// сверена с клиентом 8.3.27 на трёх реквизитах УТ 11.5 (ADR-0208).
std::u16string attributePropertyRecord(std::u16string_view guid, std::u16string_view name,
                                       int fillChecking, int multiLine, int extendedEdit,
                                       std::u16string_view type) {
    return u"{6,{27,{2,{3,{1,0," + std::u16string(guid) + u"},\"" + std::u16string(name) +
           u"\",{1,\"ru\",\"" + std::u16string(name) +
           u"\"},\"\",0,0,00000000-0000-0000-0000-000000000000,0},{\"Pattern\"," +
           std::u16string(type) + u"}},0,{0},{1,\"ru\",\"подсказка\"},0,\"\"," +
           std::u16string(1, static_cast<char16_t>(u'0' + multiLine)) + u",{\"U\"},{\"U\"},0," +
           u"00000000-0000-0000-0000-000000000000,2," +
           std::u16string(1, static_cast<char16_t>(u'0' + fillChecking)) +
           u",{5006,0},{3,0,0},{0,0}," +
           std::u16string(1, static_cast<char16_t>(u'0' + extendedEdit)) +
           u",{0},{\"S\",\"\"},0,0,0},0,1,1,0,"
           u"{1,00000000-0000-0000-0000-000000000000}}";
}

struct SyntheticConfiguration {
    std::vector<v8test::TestElement> elements;
};

SyntheticConfiguration buildConfiguration() {
    const std::u16string priceAttribute = u"{" +
                                          descriptor(kPriceGuid, u"Цена", u"Цена реализации") +
                                          u"," + u"{\"Pattern\",{\"N\",15,2}}}";
    const std::u16string quantityAttribute =
        u"{" + descriptor(kQuantityGuid, u"Количество", u"Количество") + u"}";
    const std::u16string rowsItem =
        u"{" + descriptor(kRowsGuid, u"Строки", u"Строки") + u"," +
        entryTable(u"888744e1-b616-11d4-9436-004095e12fc7", quantityAttribute) + u"}";

    const std::u16string catalog =
        u"{" + descriptor(kCatalogGuid, u"Товары", u"Товары номенклатуры") + u"," +
        entryTable(u"cf4abea7-37b2-11d4-940f-008048da11f9", priceAttribute) + u"," +
        entryTable(u"932159f9-95b2-4e76-a8dd-8849fe5c5ded", rowsItem) + u"," +
        referenceTable(u"fdf816d2-1ead-11d5-b975-0050bae0a95d", kFormGuid) + u"}";

    const std::u16string config =
        u"{216," + descriptor(kRootGuid, u"УправлениеТорговлей", u"Управление торговлей") +
        u",\"\",{" + std::u16string(u"cf4abea6-37b2-11d4-940f-008048da11f9") + u",2,\"" +
        kCatalogGuid + u"\",\"" + kWarehouseGuid + u"\"},{" +
        u"061d872a-5787-460e-95ac-ed74ea3a3e84,1,\"" + kDocumentGuid + u"\"}}";

    // Табличная часть у документа: два реквизита, различающихся только
    // «Многострочным» — по ним и проверяется разбор записи свойства.
    const std::u16string document =
        u"{" + descriptor(kDocumentGuid, u"Продажа", u"Продажа") + u"," +
        u"{45e46cbc-3e24-4165-8b7b-cc98a6f80211,2," +
        attributePropertyRecord(kMultiLineGuid, u"Назначение", 0, 1, 1, u"{\"S\",100,1}") + u"," +
        attributePropertyRecord(kPlainGuid, u"Количество", 1, 0, 0, u"{\"S\",5,1}") + u"}}";

    SyntheticConfiguration result;
    result.elements = {
        {u"root", textBytes(u"{2," + std::u16string(kRootGuid) + u",}"), true, 0},
        {u"version", textBytes(u"{216,0,{80327,0}}"), true, 0},
        {kRootGuid, textBytes(config), true, 0},
        {kCatalogGuid, textBytes(catalog), true, 0},
        {kWarehouseGuid, textBytes(descriptor(kWarehouseGuid, u"Склады", u"Склады")), true, 0},
        {kDocumentGuid, textBytes(document), true, 0},
        {kFormGuid, textBytes(descriptor(kFormGuid, u"ФормаТовара", u"Форма товара")), true, 0},
    };
    return result;
}

} // namespace

V8_TEST(cf_text_parses_lists_empty_values_and_escaped_quotes) {
    v8::metadata::cf::TextNode root;
    v8::metadata::cf::TextError error;

    CHECK(v8::metadata::cf::parseText(u"{2,{\"a\"\"b\"},,7}", root, &error));
    CHECK(!error.isValid());
    CHECK(root.isList());
    CHECK_EQ(root.children.size(), std::size_t{4});

    CHECK_EQ(root.children[0].toInteger(), 2);
    CHECK(root.children[1].isList());
    CHECK_EQ(root.children[1].children.size(), std::size_t{1});
    CHECK_EQ(root.children[1].children[0].value, u"a\"b");
    CHECK(root.children[2].isEmpty());
    CHECK_EQ(root.children[3].toInteger(), 7);
}

V8_TEST(cf_text_accepts_sequence_and_rejects_broken_input) {
    v8::metadata::cf::TextNode sequence;
    CHECK(v8::metadata::cf::parseSequence(u"{1}, {2}", sequence, nullptr));
    CHECK_EQ(sequence.children.size(), std::size_t{2});

    v8::metadata::cf::TextNode single;
    CHECK(v8::metadata::cf::parseSequence(u"{1}", single, nullptr));
    CHECK(single.isList());
    CHECK_EQ(single.children.size(), std::size_t{1});

    v8::metadata::cf::TextNode broken;
    v8::metadata::cf::TextError error;
    CHECK(!v8::metadata::cf::parseText(u"{1,", broken, &error));
    CHECK(error.isValid());
    CHECK(!error.message.empty());
}

V8_TEST(cf_text_decodes_utf8_and_utf16) {
    const std::string utf8 = v8::base::toUtf8(u"Справочники");
    const std::vector<std::uint8_t> plain(utf8.begin(), utf8.end());

    std::u16string encoding;
    const auto decoded = v8::metadata::cf::decodeText(plain, &encoding);
    CHECK(decoded.has_value());
    CHECK_EQ(*decoded, u"Справочники");
    CHECK_EQ(encoding, u"UTF-8");

    const std::vector<std::uint8_t> utf16 = utf16LeBytes(u"Справочники", true);
    const auto decoded16 = v8::metadata::cf::decodeText(utf16, &encoding);
    CHECK(decoded16.has_value());
    CHECK_EQ(*decoded16, u"Справочники");
    CHECK_EQ(encoding, u"UTF-16LE (BOM)");
}

V8_TEST(cf_text_normalizes_guid) {
    CHECK(v8::metadata::cf::isGuidText(u"CF4ABEA6-37B2-11d4-940f-008048DA11F9"));
    CHECK(!v8::metadata::cf::isGuidText(u"cf4abea6-37b2-11d4-940f"));
    CHECK_EQ(v8::metadata::cf::normalizeGuidText(u"CF4ABEA6-37B2-11d4-940F-008048DA11F9"),
             u"cf4abea6-37b2-11d4-940f-008048da11f9");
}

V8_TEST(cf_text_serializes_empty_positions_and_quotes_back) {
    using v8::metadata::cf::TextNode;
    using v8::metadata::cf::TextWriteOptions;

    // One value per line off: the written text is the compact spelling, so a
    // compact input has to come back character for character.  Empty positions
    // are the interesting part: `{2,}` and `{,}` differ from `{2}`.
    const std::u16string_view compact[] = {
        u"{}",
        u"7",
        u"-1.5",
        u"\"x\"",
        u"\"\"",
        u"{2,}",
        u"{,}",
        u"{,7}",
        u"{2,{\"a\"\"b\"},,7}",
        u"{1,{2,{3,4}},{}}",
        u"cf4abea6-37b2-11d4-940f-008048da11f9",
    };
    for (const std::u16string_view input : compact) {
        TextNode root;
        CHECK(v8::metadata::cf::parseText(input, root, nullptr));
        CHECK_EQ(v8::metadata::cf::serializeText(root, TextWriteOptions{0, 0}), input);
    }
}

V8_TEST(cf_text_serializes_data_format_table_and_multiline_strings) {
    using v8::metadata::cf::TextNode;
    using v8::metadata::cf::TextWriteOptions;

    // The table of data formats of a real template, and a cell text with a
    // newline inside: the parser keeps the newline, so writing must not fold
    // it into an escape of any kind.
    const std::u16string_view inputs[] = {
        u"{2,{1,1,{\"ru\",\"ЧЦ=15; ЧДЦ=2\"}},{1,1,{\"ru\",\"ДФ=dd.MM.yyyy\"}}}",
        u"{1,1,{\"ru\",\"Итого\nпо документу\"}}",
    };
    for (const std::u16string_view input : inputs) {
        TextNode root;
        CHECK(v8::metadata::cf::parseText(input, root, nullptr));
        const std::u16string text = v8::metadata::cf::serializeText(root, TextWriteOptions{0, 0});
        CHECK_EQ(text, input);

        TextNode again;
        CHECK(v8::metadata::cf::parseText(text, again, nullptr));
        CHECK_EQ(again.children.size(), root.children.size());
    }
}

V8_TEST(cf_text_writes_multiline_layout_that_parses_back) {
    using v8::metadata::cf::TextNode;
    using v8::metadata::cf::TextWriteOptions;

    TextNode root;
    CHECK(v8::metadata::cf::parseText(u"{2,}", root, nullptr));
    const std::u16string spread = v8::metadata::cf::serializeText(root);
    CHECK(spread.find(u'\n') != std::u16string::npos);

    TextNode again;
    CHECK(v8::metadata::cf::parseText(spread, again, nullptr));
    CHECK_EQ(again.children.size(), std::size_t{2});
    CHECK(again.children[1].isEmpty());

    TextNode nested;
    CHECK(v8::metadata::cf::parseText(u"{1,{2,3},{4,{5}}}", nested, nullptr));
    const std::u16string nestedText = v8::metadata::cf::serializeText(nested);
    CHECK(nestedText.find(u'\n') != std::u16string::npos);

    TextNode nestedAgain;
    CHECK(v8::metadata::cf::parseText(nestedText, nestedAgain, nullptr));
    CHECK_EQ(v8::metadata::cf::serializeText(nestedAgain, TextWriteOptions{0, 0}),
             u"{1,{2,3},{4,{5}}}");
}


V8_TEST(cf_catalog_knows_categories_and_sections) {
    using v8::metadata::cf::SectionKind;

    const v8::metadata::cf::CategoryInfo* catalogs =
        v8::metadata::cf::category(u"CF4ABEA6-37B2-11D4-940F-008048DA11F9");
    CHECK(catalogs != nullptr);
    CHECK_EQ(catalogs->title, u"Справочники");
    CHECK_EQ(catalogs->typeTitle, u"Справочник");

    SectionKind kind = SectionKind::Values;
    CHECK(
        v8::metadata::cf::sectionKindForTableGuid(u"cf4abea7-37b2-11d4-940f-008048da11f9", &kind));
    CHECK(kind == SectionKind::Attributes);
    CHECK(
        !v8::metadata::cf::sectionKindForTableGuid(u"00000000-0000-0000-0000-000000000000", &kind));

    const std::vector<v8::metadata::cf::SectionLayout>* layout =
        v8::metadata::cf::layoutForCategory(u"cf4abea6-37b2-11d4-940f-008048da11f9");
    CHECK(layout != nullptr);
    CHECK(!layout->empty());
    CHECK(v8::metadata::cf::hasComposition(catalogs->guid));
    CHECK(!v8::metadata::cf::hasComposition(u"0fe48980-252d-11d6-a3c7-0050bae0a776"));
}

V8_TEST(cf_catalog_knows_object_module_slots) {
    // Номера элементов у каждого вида свои: справочник держит модуль менеджера
    // в .3, документ — в .2, регистр набора записей — в .1 (ADR-0016).
    const auto slots = [](const char16_t* categoryGuid) {
        return v8::metadata::cf::objectModuleSlots(categoryGuid);
    };
    const auto expectSlot = [](const v8::metadata::cf::ObjectModuleSlot& slot,
                               const char16_t* title, int number) {
        CHECK_EQ(slot.title, std::u16string(title));
        CHECK_EQ(slot.number, number);
    };

    const std::vector<v8::metadata::cf::ObjectModuleSlot>& catalogs =
        slots(u"cf4abea6-37b2-11d4-940f-008048da11f9");
    CHECK_EQ(catalogs.size(), std::size_t{2});
    if (catalogs.size() == 2) {
        expectSlot(catalogs[0], u"Модуль объекта", 0);
        expectSlot(catalogs[1], u"Модуль менеджера", 3);
    }

    const std::vector<v8::metadata::cf::ObjectModuleSlot>& documents =
        slots(u"061d872a-5787-460e-95ac-ed74ea3a3e84");
    CHECK_EQ(documents.size(), std::size_t{2});
    if (documents.size() == 2) {
        expectSlot(documents[0], u"Модуль объекта", 0);
        expectSlot(documents[1], u"Модуль менеджера", 2);
    }

    const std::vector<v8::metadata::cf::ObjectModuleSlot>& registers =
        slots(u"13134201-f60b-11d5-a3c7-0050bae0a776");
    CHECK_EQ(registers.size(), std::size_t{2});
    if (registers.size() == 2) {
        expectSlot(registers[0], u"Модуль набора записей", 1);
        expectSlot(registers[1], u"Модуль менеджера", 2);
    }

    const std::vector<v8::metadata::cf::ObjectModuleSlot>& accounting =
        slots(u"2deed9b8-0056-4ffe-a473-c20a6c32a0bc");
    CHECK_EQ(accounting.size(), std::size_t{2});
    if (accounting.size() == 2) {
        expectSlot(accounting[0], u"Модуль набора записей", 6);
        expectSlot(accounting[1], u"Модуль менеджера", 7);
    }

    const std::vector<v8::metadata::cf::ObjectModuleSlot>& commonModules =
        slots(u"0fe48980-252d-11d6-a3c7-0050bae0a776");
    CHECK_EQ(commonModules.size(), std::size_t{1});
    if (!commonModules.empty()) {
        expectSlot(commonModules[0], u"Модуль", 0);
    }

    // Перечисления и роли модулей не имеют — контекстное меню им не нужно.
    CHECK(slots(u"f6a80749-5ad7-400b-8519-39dc5dff2542").empty());
    CHECK(slots(u"09736b02-9cac-4e3f-b4f7-d3e9576ab948").empty());

    // Двойной клик открывает модуль только у общего модуля: у остальных видов
    // он лишь один из пунктов контекстного меню (ADR-0017).
    CHECK_EQ(v8::metadata::cf::defaultObjectModuleIndex(u"0fe48980-252d-11d6-a3c7-0050bae0a776"),
             0);
    CHECK_EQ(v8::metadata::cf::defaultObjectModuleIndex(u"CF4ABEA6-37B2-11D4-940F-008048DA11F9"),
             -1);
    CHECK_EQ(v8::metadata::cf::defaultObjectModuleIndex(u"f6a80749-5ad7-400b-8519-39dc5dff2542"),
             -1);
}

V8_TEST(cf_reader_reads_object_modules) {
    SyntheticConfiguration configuration = buildConfiguration();
    configuration.elements.push_back({std::u16string(kCatalogGuid) + u".0",
                                      nestedModuleContainer(u"// модуль объекта"), true, 0});
    configuration.elements.push_back(
        {std::u16string(kCatalogGuid) + u".3", textBytes(u"// модуль менеджера"), true, 0});
    configuration.elements.push_back({std::u16string(kDocumentGuid) + u".2",
                                      textBytes(u"// модуль менеджера документа"), true, 0});

    const auto reader = openSynthetic(".cf", configuration.elements);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        return;
    }

    const v8::metadata::cf::Configuration& cfg = reader->configuration();
    const v8::metadata::cf::Object* catalog = cfg.object(kCatalogGuid);
    CHECK(catalog != nullptr);
    if (catalog == nullptr) {
        return;
    }
    const std::vector<v8::metadata::cf::ObjectModule> modules = reader->objectModules(*catalog);
    CHECK_EQ(modules.size(), std::size_t{2});
    if (modules.size() == 2) {
        CHECK_EQ(modules[0].title, u"Модуль объекта");
        CHECK_EQ(modules[0].elementName, std::u16string(kCatalogGuid) + u".0");
        CHECK(modules[0].present);
        CHECK_EQ(modules[0].text, u"// модуль объекта");
        CHECK_EQ(modules[1].title, u"Модуль менеджера");
        CHECK_EQ(modules[1].elementName, std::u16string(kCatalogGuid) + u".3");
        CHECK(modules[1].present);
        CHECK_EQ(modules[1].text, u"// модуль менеджера");
    }

    const v8::metadata::cf::Object* document = cfg.object(kDocumentGuid);
    CHECK(document != nullptr);
    if (document != nullptr) {
        const std::vector<v8::metadata::cf::ObjectModule> documentModules =
            reader->objectModules(*document);
        CHECK_EQ(documentModules.size(), std::size_t{2});
        if (documentModules.size() == 2) {
            CHECK_EQ(documentModules[0].elementName, std::u16string(kDocumentGuid) + u".0");
            CHECK(!documentModules[0].present);
            CHECK_EQ(documentModules[1].elementName, std::u16string(kDocumentGuid) + u".2");
            CHECK(documentModules[1].present);
            CHECK_EQ(documentModules[1].text, u"// модуль менеджера документа");
        }
    }

    // У второго справочника («Склады») модулей в файле нет: записи есть, но
    // элементы отсутствуют — 1С в этом случае открывает пустой модуль.
    const v8::metadata::cf::Object* warehouse = cfg.object(kWarehouseGuid);
    CHECK(warehouse != nullptr);
    if (warehouse != nullptr) {
        const std::vector<v8::metadata::cf::ObjectModule> warehouseModules =
            reader->objectModules(*warehouse);
        CHECK_EQ(warehouseModules.size(), std::size_t{2});
        for (const v8::metadata::cf::ObjectModule& module : warehouseModules) {
            CHECK(!module.present);
            CHECK(module.text.empty());
        }
    }
}

V8_TEST(cf_reader_reads_common_module_text) {
    // 8.3 keeps a common module's only text in `<guid>.0`, and the collection
    // is an ordinary metadata category.  This is the data the designer's
    // double click shows (ADR-0017).
    const std::u16string config = u"{216," + descriptor(kRootGuid, u"Тестовая", u"Тестовая") +
                                  u",{\"0fe48980-252d-11d6-a3c7-0050bae0a776\",1,\"" +
                                  kCommonModuleGuid + u"\"}}";
    const std::u16string elementName = std::u16string(kCommonModuleGuid) + u".0";

    const std::vector<v8test::TestElement> elements = {
        {u"root", textBytes(u"{2," + std::u16string(kRootGuid) + u",}"), true, 0},
        {kRootGuid, textBytes(config), true, 0},
        {kCommonModuleGuid,
         textBytes(descriptor(kCommonModuleGuid, u"ОбщегоНазначения", u"Общего назначения")), true,
         0},
        {elementName, nestedModuleContainer(u"// общий модуль"), true, 0},
    };

    const auto reader = openSynthetic(".cf", elements);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        return;
    }

    const v8::metadata::cf::Configuration& configuration = reader->configuration();
    const v8::metadata::cf::Category* category =
        configuration.category(u"0fe48980-252d-11d6-a3c7-0050bae0a776");
    CHECK(category != nullptr);
    if (category == nullptr) {
        return;
    }
    CHECK_EQ(category->title, u"Общие модули");
    CHECK_EQ(category->objects.size(), std::size_t{1});
    if (category->objects.empty()) {
        return;
    }

    const v8::metadata::cf::Object& object = category->objects[0];
    CHECK_EQ(object.name, u"ОбщегоНазначения");
    CHECK_EQ(v8::metadata::cf::defaultObjectModuleIndex(category->guid), 0);

    const std::vector<v8::metadata::cf::ObjectModule> modules = reader->objectModules(object);
    CHECK_EQ(modules.size(), std::size_t{1});
    if (!modules.empty()) {
        CHECK_EQ(modules[0].title, u"Модуль");
        CHECK_EQ(modules[0].elementName, elementName);
        CHECK(modules[0].present);
        CHECK_EQ(modules[0].text, u"// общий модуль");
    }
}

V8_TEST(cf_reader_builds_metadata_from_container) {
    const SyntheticConfiguration synthetic = buildConfiguration();
    const auto reader = openSynthetic(".cf", synthetic.elements);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        return;
    }

    v8::metadata::cf::Configuration& configuration = reader->configuration();
    CHECK_EQ(configuration.name, u"УправлениеТорговлей");
    CHECK_EQ(configuration.synonym, u"Управление торговлей");
    CHECK_EQ(configuration.version, u"80327");
    CHECK_EQ(configuration.configGuid, std::u16string(kRootGuid));
    CHECK(configuration.kind == v8::metadata::cf::ConfigurationKind::Configuration);
    CHECK_EQ(configuration.formatVersion, 15);
    CHECK(configuration.warnings.empty());
    CHECK_EQ(configuration.categories.size(), std::size_t{2});
    CHECK_EQ(configuration.objectCount(), std::size_t{3});

    v8::metadata::cf::Category* catalogs =
        configuration.category(u"cf4abea6-37b2-11d4-940f-008048da11f9");
    CHECK(catalogs != nullptr);
    if (catalogs == nullptr) {
        return;
    }
    CHECK_EQ(catalogs->objects.size(), std::size_t{2});

    v8::metadata::cf::Object* goods = nullptr;
    for (v8::metadata::cf::Object& object : catalogs->objects) {
        if (object.name == u"Товары") {
            goods = &object;
        }
    }
    CHECK(goods != nullptr);
    if (goods == nullptr) {
        return;
    }
    CHECK_EQ(goods->synonym, u"Товары номенклатуры");
    CHECK(goods->elementFound);
    CHECK(goods->descriptorFound);

    CHECK(reader->loadSections(*goods));
    CHECK(goods->sectionsLoaded);
    CHECK(goods->hasSections());

    const v8::metadata::cf::Section* attributes =
        goods->section(v8::metadata::cf::SectionKind::Attributes);
    CHECK(attributes != nullptr);
    if (attributes != nullptr) {
        CHECK_EQ(attributes->entries.size(), std::size_t{1});
        CHECK_EQ(attributes->entries[0].name, u"Цена");
        CHECK_EQ(attributes->entries[0].synonym, u"Цена реализации");
        CHECK_EQ(attributes->entries[0].typeText, u"Число(15,2)");
    }

    const v8::metadata::cf::Section* tabular =
        goods->section(v8::metadata::cf::SectionKind::TabularSections);
    CHECK(tabular != nullptr);
    if (tabular != nullptr) {
        CHECK_EQ(tabular->entries.size(), std::size_t{1});
        CHECK_EQ(tabular->entries[0].name, u"Строки");
        CHECK_EQ(tabular->entries[0].children.size(), std::size_t{1});
        CHECK_EQ(tabular->entries[0].children[0].name, u"Количество");
    }

    const v8::metadata::cf::Section* forms = goods->section(v8::metadata::cf::SectionKind::Forms);
    CHECK(forms != nullptr);
    if (forms != nullptr) {
        CHECK_EQ(forms->entries.size(), std::size_t{1});
        CHECK_EQ(forms->entries[0].name, u"ФормаТовара");
        CHECK_EQ(forms->entries[0].typeTitle, u"Форма");
    }
}

V8_TEST(cf_reader_reads_attribute_multi_line_and_fill_check) {
    const SyntheticConfiguration synthetic = buildConfiguration();
    const auto reader = openSynthetic(".cf", synthetic.elements);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        return;
    }

    v8::metadata::cf::Configuration& configuration = reader->configuration();
    v8::metadata::cf::Object* document = nullptr;
    for (v8::metadata::cf::Category& category : configuration.categories) {
        for (v8::metadata::cf::Object& object : category.objects) {
            if (object.name == u"Продажа") {
                document = &object;
            }
        }
    }
    CHECK(document != nullptr);
    if (document == nullptr) {
        return;
    }
    CHECK(reader->loadSections(*document));
    const v8::metadata::cf::Section* attributes =
        document->section(v8::metadata::cf::SectionKind::Attributes);
    CHECK(attributes != nullptr);
    if (attributes == nullptr) {
        return;
    }
    CHECK_EQ(attributes->entries.size(), std::size_t{2});
    if (attributes->entries.size() != 2) {
        return;
    }
    // Запись свойства несёт «Многострочный» и «Проверку заполнения» на разных
    // местах: без второго поля формы УТ расходятся по высоте (у «Назначения
    // аванса» клиент рисует две строки, ADR-0208).
    CHECK_EQ(attributes->entries[0].name, u"Назначение");
    CHECK(attributes->entries[0].multiLine);
    CHECK_EQ(attributes->entries[0].fillChecking, 0);
    CHECK_EQ(attributes->entries[1].name, u"Количество");
    CHECK(!attributes->entries[1].multiLine);
    CHECK_EQ(attributes->entries[1].fillChecking, 1);
}

V8_TEST(cf_reader_reads_form_payload_by_reference) {
    SyntheticConfiguration synthetic = buildConfiguration();
    const std::u16string formBody = u"{4,{50,0},\"\",{4,0},{0,0}}";
    const std::u16string payloadName = v8::metadata::cf::referencePayloadName(kFormGuid);
    CHECK_EQ(payloadName, std::u16string(kFormGuid) + u".0");
    synthetic.elements.push_back({payloadName, textBytes(formBody), true, 0});

    const auto reader = openSynthetic(".cf", synthetic.elements);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        return;
    }

    v8::metadata::cf::Configuration& configuration = reader->configuration();
    v8::metadata::cf::Category* catalogs =
        configuration.category(u"cf4abea6-37b2-11d4-940f-008048da11f9");
    CHECK(catalogs != nullptr);
    if (catalogs == nullptr || catalogs->objects.empty()) {
        return;
    }
    v8::metadata::cf::Object& goods = catalogs->objects[0];
    CHECK(reader->loadSections(goods));
    const v8::metadata::cf::Section* forms = goods.section(v8::metadata::cf::SectionKind::Forms);
    CHECK(forms != nullptr);
    if (forms == nullptr || forms->entries.empty()) {
        return;
    }
    const v8::metadata::cf::Entry& entry = forms->entries[0];

    std::vector<std::uint8_t> payload;
    std::u16string error;
    CHECK(reader->readElementPayload(v8::metadata::cf::referencePayloadName(entry.guid), &payload,
                                     &error));
    CHECK_EQ(payload, textBytes(formBody));
    CHECK(error.empty());

    const bool missing = reader->readElementPayload(u"missing.0", &payload, &error);
    CHECK(!missing);
    CHECK(!error.empty());
}

V8_TEST(cf_reader_recognises_external_processing) {
    const std::u16string objectText =
        u"{" + descriptor(kCatalogGuid, u"ЗагрузкаТоваров", u"Загрузка товаров") + u"," +
        entryTable(u"ec6bb5e5-b7a8-4d75-bec9-658107a699cf",
                   u"{" + descriptor(kPriceGuid, u"Количество", u"Количество") + u"}") +
        u"}";

    const std::vector<v8test::TestElement> elements = {
        {u"root", textBytes(u"{2," + std::u16string(kRootGuid) + u",}"), true, 0},
        {kRootGuid, textBytes(objectText), true, 0},
    };

    const auto reader = openSynthetic(".epf", elements);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        return;
    }

    const v8::metadata::cf::Configuration& configuration = reader->configuration();
    CHECK(configuration.kind == v8::metadata::cf::ConfigurationKind::ExternalProcessing);
    CHECK_EQ(configuration.name, u"ЗагрузкаТоваров");
    CHECK_EQ(configuration.categories.size(), std::size_t{1});

    const v8::metadata::cf::Category& category = configuration.categories[0];
    CHECK_EQ(category.title, u"Внешняя обработка");
    CHECK_EQ(category.objects.size(), std::size_t{1});

    v8::metadata::cf::Object& object = reader->configuration().categories[0].objects[0];
    CHECK(object.rootObject);
    CHECK(reader->loadSections(object));
    const v8::metadata::cf::Section* attributes =
        object.section(v8::metadata::cf::SectionKind::Attributes);
    CHECK(attributes != nullptr);
    if (attributes != nullptr) {
        CHECK_EQ(attributes->entries.size(), std::size_t{1});
        CHECK_EQ(attributes->entries[0].name, u"Количество");
    }
}

V8_TEST(cf_reader_reads_extension_configinfo) {
    const std::u16string extensionRoot =
        u"{216," + descriptor(kRootGuid, u"Расширение", u"Расширение конфигурации") + u"," +
        u"{\"cf4abea6-37b2-11d4-940f-008048da11f9\",1,\"" + kCatalogGuid + u"\"}}";

    const std::vector<v8test::TestElement> elements = {
        {u"configinfo", textBytes(u"{" + std::u16string(kRootGuid) + u",}"), true, 0},
        {kRootGuid, textBytes(extensionRoot), true, 0},
        {kCatalogGuid, textBytes(descriptor(kCatalogGuid, u"Товары", u"Товары")), true, 0},
    };

    const auto reader = openSynthetic(".cfe", elements);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        return;
    }

    const v8::metadata::cf::Configuration& configuration = reader->configuration();
    CHECK(configuration.kind == v8::metadata::cf::ConfigurationKind::Extension);
    CHECK_EQ(configuration.kindTitle, u"Расширение конфигурации");
    CHECK_EQ(configuration.configGuid, std::u16string(kRootGuid));
    CHECK_EQ(configuration.name, u"Расширение");
    CHECK_EQ(configuration.categories.size(), std::size_t{1});
    CHECK_EQ(configuration.categories[0].objects.size(), std::size_t{1});
}

V8_TEST(cf_reader_reads_root_modules) {
    // `root` names the descriptor element; the module elements are named after
    // the configuration object's own GUID, which differs from it.
    const std::u16string config = u"{216," + descriptor(kObjectGuid, u"Тестовая", u"Тестовая") +
                                  u"," + u"{\"cf4abea6-37b2-11d4-940f-008048da11f9\",1,\"" +
                                  kCatalogGuid + u"\"}}";
    const std::u16string prefix = std::u16string(kObjectGuid) + u".";

    const std::vector<v8test::TestElement> elements = {
        {u"root", textBytes(u"{2," + std::u16string(kRootGuid) + u",}"), true, 0},
        {kRootGuid, textBytes(config), true, 0},
        {kCatalogGuid, textBytes(descriptor(kCatalogGuid, u"Товары", u"Товары")), true, 0},
        {prefix + u"6", nestedModuleContainer(u"// модуль приложения"), true, 0},
        {prefix + u"7", nestedModuleContainer(u"// модуль сеанса"), true, 0},
        // Layouts that keep the module text in the element itself.
        {prefix + u"0", textBytes(u"// модуль обычного приложения"), true, 0},
    };

    const auto reader = openSynthetic(".cf", elements);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        return;
    }

    const std::vector<v8::metadata::cf::RootModule> modules = reader->rootModules();
    CHECK_EQ(modules.size(), std::size_t{4});

    CHECK(modules[0].kind == v8::metadata::cf::RootModuleKind::ManagedApplication);
    CHECK_EQ(modules[0].title, u"Модуль управляемого приложения");
    CHECK(modules[0].present);
    CHECK_EQ(modules[0].elementName, prefix + u"6");
    CHECK_EQ(modules[0].text, u"// модуль приложения");

    CHECK(modules[1].kind == v8::metadata::cf::RootModuleKind::Session);
    CHECK_EQ(modules[1].title, u"Модуль сеанса");
    CHECK(modules[1].present);
    CHECK_EQ(modules[1].elementName, prefix + u"7");
    CHECK_EQ(modules[1].text, u"// модуль сеанса");

    CHECK(modules[2].kind == v8::metadata::cf::RootModuleKind::ExternalConnection);
    CHECK_EQ(modules[2].title, u"Модуль внешнего соединения");
    CHECK(!modules[2].present);
    CHECK(modules[2].elementName.empty());
    CHECK(modules[2].text.empty());

    CHECK(modules[3].kind == v8::metadata::cf::RootModuleKind::OrdinaryApplication);
    CHECK_EQ(modules[3].title, u"Модуль обычного приложения");
    CHECK(modules[3].present);
    CHECK_EQ(modules[3].text, u"// модуль обычного приложения");

    CHECK_EQ(
        v8::metadata::cf::rootModuleSuffix(v8::metadata::cf::RootModuleKind::ManagedApplication),
        6);
    CHECK_EQ(v8::metadata::cf::rootModuleSuffix(v8::metadata::cf::RootModuleKind::Session), 7);
    CHECK_EQ(
        v8::metadata::cf::rootModuleSuffix(v8::metadata::cf::RootModuleKind::ExternalConnection),
        5);
    CHECK_EQ(
        v8::metadata::cf::rootModuleSuffix(v8::metadata::cf::RootModuleKind::OrdinaryApplication),
        0);
}

V8_TEST(cf_reader_has_no_root_modules_without_descriptor) {
    // An external processing has no configuration object, hence no root
    // modules: the list is still four entries, all absent.
    const std::vector<v8test::TestElement> elements = {
        {u"root", textBytes(u"{2," + std::u16string(kRootGuid) + u",}"), true, 0},
        {kRootGuid, textBytes(descriptor(kRootGuid, u"Обработка", u"Обработка")), true, 0},
    };

    const auto reader = openSynthetic(".epf", elements);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        return;
    }

    const std::vector<v8::metadata::cf::RootModule> modules = reader->rootModules();
    CHECK_EQ(modules.size(), std::size_t{4});
    for (const v8::metadata::cf::RootModule& module : modules) {
        CHECK(!module.present);
        CHECK(module.text.empty());
    }
}

V8_TEST(cf_reader_opens_real_file_when_configured) {
    const std::string path = v8test::envValue("V8_TEST_CF");
    if (path.empty()) {
        return;
    }

    std::u16string error;
    const auto reader = v8::metadata::cf::Reader::open(path, &error);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }

    const v8::metadata::cf::Configuration& configuration = reader->configuration();
    CHECK(!configuration.name.empty() || !configuration.configGuid.empty());
    CHECK(configuration.objectCount() > 0);
    for (const v8::metadata::cf::Category& category : configuration.categories) {
        for (const v8::metadata::cf::Object& object : category.objects) {
            if (object.elementFound && object.descriptorFound) {
                CHECK(!object.displayName().empty());
                return;
            }
        }
    }
    CHECK(false);
}

V8_TEST(cf_reader_opens_real_1cd_when_configured) {
    const std::string path = v8test::envValue("V8TOOLKIT_1CD_FIXTURE");
    if (path.empty()) {
        return;
    }

    std::u16string error;
    const auto reader = v8::metadata::cf::Reader::open(path, &error);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }

    const v8::metadata::cf::Configuration& configuration = reader->configuration();
    CHECK_EQ(configuration.formatVersion, 0);
    CHECK(configuration.formatLabel.rfind(u"1CD ", 0) == 0);
    CHECK(!configuration.name.empty());
    CHECK(!configuration.configGuid.empty());
    CHECK(configuration.objectCount() > 0);
}
V8_TEST(cf_object_view_describes_a_catalog) {
    const SyntheticConfiguration synthetic = buildConfiguration();
    const auto reader = openSynthetic(".cf", synthetic.elements);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        return;
    }

    v8::metadata::cf::Object* goods = reader->configuration().object(kCatalogGuid);
    CHECK(goods != nullptr);
    if (goods == nullptr) {
        return;
    }

    const v8::metadata::cf::ObjectView view = v8::metadata::cf::buildObjectView(*reader, *goods);
    CHECK(!view.isEmpty());
    CHECK_EQ(view.title, u"Справочник Товары");
    CHECK_EQ(view.collectionTitle, u"Справочники");

    const v8::metadata::cf::PropertySection* main = view.section(u"Основные");
    CHECK(main != nullptr);
    if (main != nullptr) {
        // Строки палитры постоянны: пустое поле остаётся на месте, как в
        // палитре свойств конфигуратора 1С.
        CHECK_EQ(main->rows.size(), std::size_t{4});
        CHECK_EQ(main->rows[0].title, u"Имя");
        CHECK_EQ(main->rows[0].value, u"Товары");
        CHECK_EQ(main->rows[1].title, u"Синоним");
        CHECK_EQ(main->rows[1].value, u"Товары номенклатуры");
        CHECK_EQ(main->rows[2].title, u"Комментарий");
        CHECK(main->rows[2].value.empty());
        CHECK_EQ(main->rows[3].title, u"Полное имя");
        CHECK_EQ(main->rows[3].value, u"Справочник.Товары");
    }

    // Разделы палитры перечислены в порядке дерева, как в конфигураторе 1С.
    const v8::metadata::cf::PropertySection* attributes = view.section(u"Реквизиты");
    CHECK(attributes != nullptr);
    if (attributes != nullptr) {
        CHECK_EQ(attributes->rows.size(), std::size_t{1});
        CHECK_EQ(attributes->rows[0].title, u"Цена");
        CHECK_EQ(attributes->rows[0].value, u"Число(15,2)");
    }

    const v8::metadata::cf::PropertySection* tabular = view.section(u"Табличные части");
    CHECK(tabular != nullptr);
    if (tabular != nullptr) {
        CHECK_EQ(tabular->rows.size(), std::size_t{1});
        CHECK_EQ(tabular->rows[0].title, u"Строки");
        CHECK(tabular->rows[0].value.empty());
        CHECK_EQ(tabular->rows[0].children.size(), std::size_t{1});
        CHECK_EQ(tabular->rows[0].children[0].title, u"Количество");
    }

    const v8::metadata::cf::PropertySection* forms = view.section(u"Формы");
    CHECK(forms != nullptr);
    if (forms != nullptr) {
        CHECK_EQ(forms->rows.size(), std::size_t{1});
        CHECK_EQ(forms->rows[0].title, u"ФормаТовара");
        CHECK_EQ(forms->rows[0].value, u"Форма товара");
    }

    // Модули перечислены даже когда их нет в файле: 1С показывает их в
    // контекстном меню объекта, и палитра повторяет этот список.
    const v8::metadata::cf::PropertySection* modules = view.section(u"Модули");
    CHECK(modules != nullptr);
    if (modules != nullptr) {
        CHECK_EQ(modules->rows.size(), std::size_t{2});
        CHECK_EQ(modules->rows[0].title, u"Модуль объекта");
        CHECK_EQ(modules->rows[0].value, u"нет в файле");
        CHECK_EQ(modules->rows[1].title, u"Модуль менеджера");
    }

    const v8::metadata::cf::PropertySection* other = view.section(u"Прочее");
    CHECK(other != nullptr);
    if (other != nullptr) {
        CHECK_EQ(other->rows[0].title, u"Вид");
        CHECK_EQ(other->rows[0].value, u"Справочник");
        CHECK_EQ(other->rows[2].title, u"GUID");
        CHECK_EQ(other->rows[2].value, std::u16string(kCatalogGuid));
        CHECK_EQ(other->rows[3].title, u"Элемент в файле");
        CHECK_EQ(other->rows[3].value, std::u16string(kCatalogGuid));
    }

    // Заголовки разделов ищутся без учёта регистра, как и остальные тексты 1С.
    CHECK(view.section(u"реквизиты") != nullptr);
    CHECK(view.section(u"Модулей") == nullptr);
}

V8_TEST(cf_object_view_reports_module_presence_and_size) {
    SyntheticConfiguration synthetic = buildConfiguration();
    synthetic.elements.push_back({std::u16string(kCatalogGuid) + u".0",
                                  nestedModuleContainer(u"// модуль объекта"), true, 0});
    // Модуль-элемент есть, но его текст пуст: 1С показывает пустой редактор,
    // палитра отличает это от отсутствующего элемента.
    synthetic.elements.push_back(
        {std::u16string(kCatalogGuid) + u".3", nestedModuleContainer(u""), true, 0});

    const auto reader = openSynthetic(".cf", synthetic.elements);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        return;
    }

    v8::metadata::cf::Object* goods = reader->configuration().object(kCatalogGuid);
    CHECK(goods != nullptr);
    if (goods == nullptr) {
        return;
    }

    const v8::metadata::cf::ObjectView view = v8::metadata::cf::buildObjectView(*reader, *goods);
    const v8::metadata::cf::PropertySection* modules = view.section(u"Модули");
    CHECK(modules != nullptr);
    if (modules == nullptr) {
        return;
    }
    CHECK_EQ(modules->rows.size(), std::size_t{2});
    CHECK_EQ(modules->rows[0].title, u"Модуль объекта");
    CHECK_EQ(modules->rows[0].value, u"17 симв.");
    CHECK_EQ(modules->rows[1].title, u"Модуль менеджера");
    CHECK_EQ(modules->rows[1].value, u"пусто");
}

V8_TEST(cf_object_view_of_common_module_has_no_composition) {
    // У общего модуля нет состава: палитра состоит из «Основные», «Модули» и
    // «Прочее», а не из пустых разделов.
    const std::u16string objectText =
        u"{" + descriptor(kCommonModuleGuid, u"ОбщегоНазначения", u"Общего назначения") + u"}";
    const std::vector<v8test::TestElement> elements = {
        {u"root", textBytes(u"{2," + std::u16string(kRootGuid) + u",}"), true, 0},
        {kRootGuid,
         textBytes(u"{216," + descriptor(kRootGuid, u"Управление", u"Управление") + u"," +
                   u"{\"0fe48980-252d-11d6-a3c7-0050bae0a776\",1,\"" + kCommonModuleGuid + u"\"}}"),
         true, 0},
        {kCommonModuleGuid, textBytes(objectText), true, 0},
        {std::u16string(kCommonModuleGuid) + u".0",
         nestedModuleContainer(u"Процедура Тест()\nКонецПроцедуры"), true, 0},
    };

    const auto reader = openSynthetic(".cf", elements);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        return;
    }

    v8::metadata::cf::Object* common = reader->configuration().object(kCommonModuleGuid);
    CHECK(common != nullptr);
    if (common == nullptr) {
        return;
    }

    const v8::metadata::cf::ObjectView view = v8::metadata::cf::buildObjectView(*reader, *common);
    CHECK_EQ(view.title, u"Общий модуль ОбщегоНазначения");
    const v8::metadata::cf::PropertySection* modules = view.section(u"Модули");
    CHECK(modules != nullptr);
    if (modules != nullptr) {
        CHECK_EQ(modules->rows.size(), std::size_t{1});
        CHECK_EQ(modules->rows[0].title, u"Модуль");
        CHECK_EQ(modules->rows[0].value, u"31 симв.");
    }
    CHECK(view.section(u"Реквизиты") == nullptr);
    CHECK(view.section(u"Формы") == nullptr);
}

V8_TEST(cf_reader_reads_tabular_attributes_in_15_and_report_layouts) {
    // Таблица реквизитов табличной части у каждого вида объектов своя: у
    // справочника и документа это `888744e1`, у обработок в формате 1.5 —
    // `5d24a9d1`, у отчётов 8.3 — `c339c860`.  Все три вложены в элемент ТЧ
    // третьим членом (`{<запись свойств>},"1",{<таблица>…}`).  Без GUID
    // обработки и отчёты показывали ТЧ без колонок (ADR-0229).
    const std::u16string column =
        u"{" + descriptor(kQuantityGuid, u"Количество", u"Количество") + u"}";
    const std::u16string dpSection =
        u"{" + descriptor(kRowsGuid, u"Услуги", u"Услуги") + u",\"1\"," +
        entryTable(u"5d24a9d1-098e-11d6-b9b8-0050bae0a95d", column) + u"}";
    const std::u16string reportSection =
        u"{" + descriptor(kRowsGuid, u"Поля", u"Поля") + u",\"1\"," +
        entryTable(u"c339c860-29e2-11d6-a3c7-0050bae0a776", column) + u"}";

    const std::u16string processing =
        u"{1," + descriptor(kCatalogGuid, u"Выгрузка", u"Выгрузка") + u",5," +
        entryTable(u"2bcef0d1-0981-11d6-b9b8-0050bae0a95d", dpSection) + u"," +
        u"{3daea016-69b7-4ed4-9453-127911372fe6,0},{45556acb-826a-4f73-898a-6025fc9536e1,0}," +
        u"{d5b0e5ed-256d-401c-9c36-f630cafd8a62,0},{ec6bb5e5-b7a8-4d75-bec9-658107a699cf,0}}";
    const std::u16string report =
        u"{1," + descriptor(kWarehouseGuid, u"Остатки", u"Остатки") + u",5," +
        u"{3daea016-69b7-4ed4-9453-127911372fe6,0},{7e7123e0-29e2-11d6-a3c7-0050bae0a776,0}," +
        u"{a3b368c0-29e2-11d6-a3c7-0050bae0a776,0}," +
        entryTable(u"b077d780-29e2-11d6-a3c7-0050bae0a776", reportSection) + u"," +
        u"{e7ff38c0-ec3c-47a0-ae90-20c73ca72246,0}}";

    const std::u16string config =
        u"{216," + descriptor(kRootGuid, u"Управление", u"Управление") + u"," +
        u"{\"bf845118-327b-4682-b5c6-285d2a0eb296\",1,\"" + kCatalogGuid + u"\"}," +
        u"{\"631b75a0-29e2-11d6-a3c7-0050bae0a776\",1,\"" + kWarehouseGuid + u"\"}}";

    const std::vector<v8test::TestElement> elements = {
        {u"root", textBytes(u"{2," + std::u16string(kRootGuid) + u",}"), true, 0},
        {kRootGuid, textBytes(config), true, 0},
        {kCatalogGuid, textBytes(processing), true, 0},
        {kWarehouseGuid, textBytes(report), true, 0},
    };

    const auto reader = openSynthetic(".cf", elements);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        return;
    }

    for (const char16_t* guid : {kCatalogGuid, kWarehouseGuid}) {
        v8::metadata::cf::Object* object = reader->configuration().object(guid);
        CHECK(object != nullptr);
        if (object == nullptr) {
            continue;
        }
        CHECK(reader->loadSections(*object));
        const v8::metadata::cf::Section* tabular =
            object->section(v8::metadata::cf::SectionKind::TabularSections);
        CHECK(tabular != nullptr);
        if (tabular == nullptr) {
            continue;
        }
        CHECK_EQ(tabular->entries.size(), std::size_t{1});
        CHECK_EQ(tabular->entries[0].children.size(), std::size_t{1});
        CHECK_EQ(tabular->entries[0].children[0].name, u"Количество");
    }
}

