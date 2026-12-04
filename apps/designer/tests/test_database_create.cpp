#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>

#include "catalog_create.h"
#include "test_framework.h"
#include "v8/base/string_utils.h"
#include "v8/metadata/cf_configuration.h"
#include "v8/metadata/config_writer.h"
#include "v8/storage/database.h"
#include "v8/storage/database_create.h"

namespace {

/// Временная папка файловой базы: `1Cv8.1CD` лежит в ней, как у 1С.
class TempInfobase {
public:
    TempInfobase() {
        static int counter = 0;
        folder_ = std::filesystem::temp_directory_path() /
                  ("v8designer-create-" + std::to_string(++counter));
        std::error_code ignored;
        std::filesystem::remove_all(folder_, ignored);
        std::filesystem::create_directories(folder_);
    }
    ~TempInfobase() {
        std::error_code ignored;
        std::filesystem::remove_all(folder_, ignored);
    }
    TempInfobase(const TempInfobase&) = delete;
    TempInfobase& operator=(const TempInfobase&) = delete;

    const std::filesystem::path& folder() const {
        return folder_;
    }
    std::filesystem::path databasePath() const {
        return folder_ / "1Cv8.1CD";
    }

private:
    std::filesystem::path folder_;
};

} // namespace

/// «Файл → Создать базу…»: конфигуратор создаёт папку с `1Cv8.1CD` без
/// платформы 1С, и база сразу открывается своим же читателем (ADR-0084).
V8_TEST(designer_create_database_in_folder) {
    TempInfobase infobase;
    std::u16string error;
    if (!v8::storage::createEmptyDatabase(infobase.databasePath(), &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(std::filesystem::exists(infobase.databasePath()));
    CHECK(std::filesystem::exists(infobase.folder()));
    // Папку базы конфигуратор находит так же, как у 1С.
    CHECK(CatalogCreate::databasePath(infobase.folder()) == infobase.databasePath());

    const std::unique_ptr<v8::storage::Database> database = v8::storage::Database::open(
        CatalogCreate::databasePath(infobase.folder()), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK_EQ(database->tables().size(), 66u);
    // Конфигурации нет: узел базы открывается, но объектов в дереве ноль.
    const std::unique_ptr<v8::metadata::cf::Reader> empty =
        v8::metadata::cf::Reader::open(infobase.databasePath(), &error);
    CHECK(empty != nullptr);
    if (empty != nullptr) {
        std::size_t objects = 0;
        for (const v8::metadata::cf::Category& category : empty->configuration().categories) {
            objects += category.objects.size();
        }
        CHECK_EQ(objects, 0u);
    }
}

/// Создание базы и первый справочник в ней — весь путь конфигуратора: база
/// создаётся без платформы, а конфигурация появляется первой правкой
/// (ADR-0033, ADR-0084).
V8_TEST(designer_created_database_accepts_first_catalog) {
    TempInfobase infobase;
    std::u16string error;
    if (!v8::storage::createEmptyDatabase(infobase.databasePath(), &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }

    CatalogCreate::Request request;
    request.path = CatalogCreate::databasePath(infobase.folder());
    request.name = u"Справочник1";
    request.backup = false;
    CatalogCreate::Report report;
    if (!CatalogCreate::create(request, &report, &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(report.configurationCreated);
    CHECK(report.tableName == u"_Reference53");
    CHECK_EQ(report.tableNumber, 53u);

    // Дерево Конфигуратора читает записанный справочник.
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(infobase.databasePath(), &error);
    if (reader == nullptr) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    bool found = false;
    for (const v8::metadata::cf::Category& category : reader->configuration().categories) {
        if (category.typeTitle != u"Справочник") {
            continue;
        }
        for (const v8::metadata::cf::Object& object : category.objects) {
            if (object.name == u"Справочник1") {
                found = true;
                CHECK_EQ(object.guid, report.uuid);
            }
        }
    }
    CHECK(found);
}

/// Созданная конфигуратором пустая база принимает первый общий модуль:
/// конфигурация появляется вместе с ним, как и со справочником (ADR-0033,
/// ADR-0084, ADR-0085).
V8_TEST(designer_created_database_accepts_first_common_module) {
    TempInfobase infobase;
    std::u16string error;
    if (!v8::storage::createEmptyDatabase(infobase.databasePath(), &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    {
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(infobase.databasePath(), options, &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
            return;
        }
        v8::metadata::CommonModuleDraft draft;
        draft.name = u"ОбщийМодуль1";
        v8::metadata::CommonModuleResult created;
        if (!v8::metadata::addCommonModule(*editor, draft, &created, &error)) {
            CHECK(false);
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
            return;
        }
        CHECK(created.configurationCreated);
        CHECK(editor->save(&error));
    }
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(infobase.databasePath(), &error);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(!reader->configuration().configGuid.empty());
    CHECK(reader->configuration().warnings.empty());
    bool found = false;
    for (const v8::metadata::cf::Category& category : reader->configuration().categories) {
        for (const v8::metadata::cf::Object& object : category.objects) {
            if (object.name == u"ОбщийМодуль1") {
                found = true;
            }
        }
    }
    CHECK(found);
}
