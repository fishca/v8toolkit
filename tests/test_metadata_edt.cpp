#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "test_framework.h"
#include "v8/base/diagnostic.h"
#include "v8/base/string_utils.h"
#include "v8/metadata/edt_project.h"
#include "v8/xml/document.h"

namespace {

namespace fs = std::filesystem;
using v8::metadata::edt::Project;

/// libstdc++ builds a path from char/wchar_t only: UTF-16 goes through wide.
fs::path fromU16(std::u16string_view text) {
#if defined(_WIN32)
    return fs::path(std::wstring(text.begin(), text.end()));
#else
    return fs::path(v8::base::toUtf8(text));
#endif
}

fs::path fixture(std::u16string_view relative) {
    const fs::path base(fs::path(V8_TEST_FIXTURES) / "edt");
    return relative.empty() ? base : base / fromU16(relative);
}

std::string readBytes(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

const v8::metadata::edt::Attribute* attribute(const Project& project, std::u16string_view object,
                                              std::u16string_view name) {
    const v8::metadata::edt::Object* found = project.configuration.findObject(object);
    if (found == nullptr) {
        return nullptr;
    }
    for (const auto& item : found->attributes) {
        if (item.name == name) {
            return &item;
        }
    }
    return nullptr;
}

} // namespace

V8_TEST(edt_opens_real_empty_project) {
    v8::base::DiagnosticSink sink;
    const auto project = v8::metadata::edt::openProject(fixture(u"empty"), &sink);
    CHECK(project.has_value());
    CHECK(!sink.hasErrors());
    if (!project.has_value()) {
        return;
    }

    CHECK_EQ(project->configuration.name, std::u16string(u"Конфигурация1"));
    CHECK_EQ(project->configuration.synonym, std::u16string(u"Конфигурация1"));
    CHECK_EQ(project->configuration.compatibilityMode, std::u16string(u"8.3.25"));
    CHECK_EQ(project->configuration.defaultRunMode, std::u16string(u"ManagedApplication"));
    CHECK_EQ(project->configuration.defaultLanguage, std::u16string(u"Русский"));
    CHECK_EQ(project->configuration.uuid,
             std::u16string(u"e2b88b87-9ba1-4c65-9d5a-df84abb3b8dc"));
    CHECK(project->configuration.objects.empty());
    CHECK_EQ(v8::metadata::edt::layoutName(project->configurationPath),
             std::u16string(u"EDT (src/Configuration)"));
}

V8_TEST(edt_real_file_round_trip_is_byte_exact) {
    const fs::path mdo = fixture(u"empty/src/Configuration/Configuration.mdo");
    const std::string bytes = readBytes(mdo);
    CHECK(!bytes.empty());

    v8::base::DiagnosticSink sink;
    const auto document = v8::xml::XmlDocument::parseUtf8(bytes, &sink);
    CHECK(document.has_value());
    CHECK(!sink.hasErrors());
    if (document.has_value()) {
        CHECK(document->serializeUtf8() == bytes);
        CHECK(document->documentElement() != nullptr);
        if (document->documentElement() != nullptr) {
            CHECK_EQ(document->documentElement()->name(),
                     std::u16string(u"mdclass:Configuration"));
        }
    }
}

V8_TEST(edt_reads_demo_project) {
    v8::base::DiagnosticSink sink;
    const auto project = v8::metadata::edt::openProject(fixture(u"demo"), &sink);
    CHECK(project.has_value());
    CHECK(!sink.hasErrors());
    if (!project.has_value()) {
        return;
    }

    const auto& configuration = project->configuration;
    CHECK_EQ(configuration.name, std::u16string(u"Демонстрационная"));
    CHECK_EQ(configuration.synonym, std::u16string(u"Демонстрационная конфигурация"));
    CHECK_EQ(configuration.version, std::u16string(u"1.2.3"));
    CHECK_EQ(configuration.objects.size(), std::size_t{5});

    CHECK_EQ(v8::metadata::edt::collectionTitle(u"Catalogs"), std::u16string(u"Справочники"));
    CHECK_EQ(v8::metadata::edt::collectionTitle(u"CommonModules"), std::u16string(u"Общие модули"));
    CHECK(v8::metadata::edt::collectionTitle(u"UnknownCollection").empty());

    const auto* catalog = configuration.findObject(u"Контрагенты");
    CHECK(catalog != nullptr);
    if (catalog == nullptr) {
        return;
    }
    CHECK_EQ(catalog->collection, std::u16string(u"Catalogs"));
    CHECK_EQ(catalog->collectionTitle, std::u16string(u"Справочники"));
    CHECK_EQ(catalog->comment, std::u16string(u"Покупатели и поставщики"));
    CHECK(!catalog->hasModule);
    CHECK_EQ(catalog->attributes.size(), std::size_t{3});
    CHECK_EQ(catalog->forms.size(), std::size_t{2});
    if (catalog->forms.size() == 2) {
        CHECK_EQ(catalog->forms[0].name, std::u16string(u"ФормаСписка"));
        CHECK_EQ(catalog->forms[0].type, std::u16string(u"ListForm"));
        CHECK_EQ(catalog->forms[1].name, std::u16string(u"ФормаЭлемента"));
        CHECK_EQ(catalog->forms[1].type, std::u16string(u"ItemForm"));
    }

    const auto* inn = attribute(*project, u"Контрагенты", u"ИНН");
    CHECK(inn != nullptr);
    if (inn != nullptr) {
        CHECK_EQ(inn->typeName, std::u16string(u"Строка(12)"));
    }
    const auto* fullName = attribute(*project, u"Контрагенты", u"НаименованиеПолное");
    CHECK(fullName != nullptr);
    if (fullName != nullptr) {
        CHECK_EQ(fullName->synonym, std::u16string(u"Наименование полное"));
        CHECK_EQ(fullName->typeName, std::u16string(u"Строка(100)"));
    }
    const auto* owner = attribute(*project, u"Контрагенты", u"ГоловнойКонтрагент");
    CHECK(owner != nullptr);
    if (owner != nullptr) {
        CHECK_EQ(owner->typeName, std::u16string(u"СправочникСсылка.Контрагенты"));
    }

    const auto* price = attribute(*project, u"Товары", u"Цена");
    CHECK(price != nullptr);
    if (price != nullptr) {
        CHECK_EQ(price->typeName, std::u16string(u"Число(15,2)"));
    }
    const auto* service = attribute(*project, u"Товары", u"Услуга");
    CHECK(service != nullptr);
    if (service != nullptr) {
        CHECK_EQ(service->typeName, std::u16string(u"Булево"));
    }
    const auto* date = attribute(*project, u"Заказ", u"Дата");
    CHECK(date != nullptr);
    if (date != nullptr) {
        CHECK_EQ(date->typeName, std::u16string(u"Дата"));
    }
    const auto* customer = attribute(*project, u"Заказ", u"Контрагент");
    CHECK(customer != nullptr);
    if (customer != nullptr) {
        CHECK_EQ(customer->typeName, std::u16string(u"СправочникСсылка.Контрагенты"));
    }

    const auto* module = configuration.findObject(u"ОбщегоНазначения");
    CHECK(module != nullptr);
    if (module != nullptr) {
        CHECK(module->hasModule);
        CHECK_EQ(module->collectionTitle, std::u16string(u"Общие модули"));
        CHECK_EQ(module->synonym, std::u16string(u"Общего назначения"));
    }

    const auto* statuses = configuration.findObject(u"Статусы");
    CHECK(statuses != nullptr);
    if (statuses != nullptr) {
        CHECK_EQ(statuses->collectionTitle, std::u16string(u"Перечисления"));
    }

    // Objects are grouped by collection, then by name.
    CHECK_EQ(configuration.objects[0].name, std::u16string(u"Контрагенты"));
    CHECK_EQ(configuration.objects[1].name, std::u16string(u"Товары"));
    CHECK_EQ(configuration.objects[2].name, std::u16string(u"ОбщегоНазначения"));
    CHECK_EQ(configuration.objects[3].name, std::u16string(u"Заказ"));
}

V8_TEST(edt_opens_from_mdo_file_and_from_configuration_dir) {
    v8::base::DiagnosticSink sink;
    const auto fromFile =
        v8::metadata::edt::openProject(fixture(u"demo/src/Configuration/Configuration.mdo"), &sink);
    CHECK(fromFile.has_value());
    if (fromFile.has_value()) {
        CHECK_EQ(fromFile->configuration.name, std::u16string(u"Демонстрационная"));
        CHECK_EQ(fromFile->configuration.objects.size(), std::size_t{5});
        CHECK_EQ(fromFile->path.filename(), std::u16string(u"demo"));
    }

    const auto fromDir =
        v8::metadata::edt::openProject(fixture(u"demo/src/Configuration"), &sink);
    CHECK(fromDir.has_value());
    if (fromDir.has_value()) {
        CHECK_EQ(fromDir->configuration.objects.size(), std::size_t{5});
    }
}

V8_TEST(edt_reports_broken_object_and_keeps_going) {
    v8::base::DiagnosticSink sink;
    const auto project = v8::metadata::edt::openProject(fixture(u"broken"), &sink);
    CHECK(project.has_value());
    CHECK(sink.hasErrors());
    if (project.has_value()) {
        CHECK_EQ(project->configuration.name, std::u16string(u"Сломанная"));
        CHECK(project->configuration.objects.empty());
    }
}

V8_TEST(edt_rejects_foreign_directory) {
    v8::base::DiagnosticSink sink;
    const auto project = v8::metadata::edt::openProject(fixture(u""), &sink);
    CHECK(!project.has_value());
    CHECK(sink.hasErrors());
    if (!sink.diagnostics().empty()) {
        CHECK(sink.diagnostics().front().message.find(u"Configuration.mdo") !=
              std::u16string::npos);
    }
}
