#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include "1cd_fixture.h"
#include "catalog_create.h"
#include "test_framework.h"
#include "v8/base/string_utils.h"
#include "v8/metadata/cf_configuration.h"
#include "v8/storage/database.h"

namespace {

std::filesystem::path& tempFolder() {
    static std::filesystem::path folder = std::filesystem::current_path();
    return folder;
}

/// Synthetic file infobase in the working folder, removed together with the
/// backup and the working copy the writer leaves next to it.
class TempDatabase {
public:
    explicit TempDatabase(const std::string& name) {
        static int counter = 0;
        path_ = tempFolder() /
                ("v8designer-catalog-" + name + "-" + std::to_string(++counter) + ".1CD");
    }
    ~TempDatabase() {
        removeBackups();
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
        std::filesystem::remove(path_.string() + ".v8tool-new", ignored);
    }
    TempDatabase(const TempDatabase&) = delete;
    TempDatabase& operator=(const TempDatabase&) = delete;

    const std::filesystem::path& path() const {
        return path_;
    }

    bool write(const std::vector<std::uint8_t>& bytes) const {
        std::ofstream stream(path_, std::ios::binary | std::ios::trunc);
        if (!stream) {
            return false;
        }
        stream.write(reinterpret_cast<const char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
        return static_cast<bool>(stream);
    }

    std::vector<std::filesystem::path> backups() const {
        const std::u16string prefix = path_.filename().u16string() + u".bak-";
        std::vector<std::filesystem::path> found;
        std::error_code ignored;
        std::filesystem::directory_iterator iterator(tempFolder(), ignored);
        if (ignored) {
            return found;
        }
        for (; iterator != std::filesystem::directory_iterator(); iterator.increment(ignored)) {
            if (ignored) {
                break;
            }
            const std::u16string name = iterator->path().filename().u16string();
            if (name.size() > prefix.size() && name.compare(0, prefix.size(), prefix) == 0) {
                found.push_back(iterator->path());
            }
        }
        return found;
    }

private:
    void removeBackups() const {
        std::error_code ignored;
        for (const std::filesystem::path& backup : backups()) {
            std::filesystem::remove(backup, ignored);
        }
    }

    std::filesystem::path path_;
};

std::string readBytes(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

std::string bytesAsText(const std::vector<std::uint8_t>& bytes) {
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

} // namespace

V8_TEST(designer_catalog_write_creates_object_and_table) {
    TempDatabase file("write");
    CHECK(file.write(v8test::buildInfileDatabase()));

    CatalogCreate::Request request;
    request.path = file.path();
    request.name = u"СправочникGUI";
    request.backup = false;
    CatalogCreate::Report report;
    std::u16string error;
    if (!CatalogCreate::create(request, &report, &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }

    CHECK(report.databasePath == file.path());
    CHECK_EQ(report.tableName, u"_Reference5");
    CHECK_EQ(report.tableNumber, 5u);
    CHECK_EQ(report.cachesReset, 1u);
    CHECK(report.backupPath.empty());
    CHECK_EQ(report.uuid.size(), 36u);

    // Таблица создана и пуста.
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    const v8::storage::Table* table = database->findTable(u"_Reference5");
    CHECK(table != nullptr);
    if (table != nullptr) {
        CHECK_EQ(table->fields().size(), 6u);
        CHECK_EQ(table->recordCount(), 0u);
    }

    // Дерево Конфигуратора читает объект тем же Reader: после записи в ветке
    // «Справочники» должен появиться новый справочник.
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(file.path(), &error);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    const v8::metadata::cf::Object* written = nullptr;
    const v8::metadata::cf::Category* catalogs = nullptr;
    for (const v8::metadata::cf::Category& category : reader->configuration().categories) {
        if (category.typeTitle == u"Справочник") {
            catalogs = &category;
            for (const v8::metadata::cf::Object& object : category.objects) {
                if (object.name == u"СправочникGUI") {
                    written = &object;
                }
            }
        }
    }
    CHECK(catalogs != nullptr);
    CHECK(written != nullptr);
    if (written != nullptr) {
        CHECK_EQ(written->guid, report.uuid);
        CHECK(written->elementFound);
    }
}

V8_TEST(designer_catalog_write_keeps_backup) {
    TempDatabase file("backup");
    CHECK(file.write(v8test::buildInfileDatabase()));

    CatalogCreate::Request request;
    request.path = file.path();
    request.name = u"СправочникБэкап";
    CatalogCreate::Report report;
    std::u16string error;
    if (!CatalogCreate::create(request, &report, &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(!report.backupPath.empty());
    CHECK(std::filesystem::exists(report.backupPath));
    // Резервная копия — то, чем была база до записи.
    CHECK_EQ(readBytes(report.backupPath), bytesAsText(v8test::buildInfileDatabase()));
    CHECK_EQ(file.backups().size(), 1u);
}

V8_TEST(designer_catalog_write_rejects_bad_name) {
    TempDatabase file("name");
    CHECK(file.write(v8test::buildInfileDatabase()));
    const std::string before = readBytes(file.path());

    CatalogCreate::Request request;
    request.path = file.path();
    request.name = u"1Справочник";
    std::u16string error;
    CHECK(!CatalogCreate::create(request, nullptr, &error));
    CHECK(error.find(u"Недопустимое имя") != std::u16string::npos);
    // Ошибка имени видна до открытия базы: файл не тронут.
    CHECK(readBytes(file.path()) == before);
    CHECK(file.backups().empty());
}

V8_TEST(designer_catalog_path_resolves_infobase_folder) {
    const std::filesystem::path folder = tempFolder() / "v8designer-catalog-infobase";
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
    std::filesystem::create_directories(folder);
    {
        std::ofstream stream(folder / "1Cv8.1CD", std::ios::binary);
        stream << "database";
    }
    CHECK(CatalogCreate::databasePath(folder) == folder / "1Cv8.1CD");

    const std::filesystem::path container = tempFolder() / "v8designer-catalog-empty.cf";
    {
        std::ofstream stream(container, std::ios::binary);
        stream << "container";
    }
    // Контейнер конфигурации и пустая папка — только для чтения.
    CHECK(CatalogCreate::databasePath(container).empty());
    CHECK(CatalogCreate::databasePath(folder / "nested").empty());

    CatalogCreate::Request request;
    request.path = container;
    request.name = u"Справочник";
    std::u16string error;
    CHECK(!CatalogCreate::create(request, nullptr, &error));
    CHECK(error.find(u"файл 1CD") != std::u16string::npos);

    std::filesystem::remove_all(folder, ignored);
    std::filesystem::remove(container, ignored);
}

/// Пустая база, созданная платформой без конфигурации: Конфигуратор сам пишет
/// первую конфигурацию и только потом справочник (ADR-0033).
V8_TEST(designer_catalog_write_initializes_empty_base) {
    TempDatabase file("initial");
    CHECK(file.write(v8test::buildUninitializedDatabase()));

    CatalogCreate::Request request;
    request.path = file.path();
    request.name = u"СправочникGUI";
    request.backup = false;
    CatalogCreate::Report report;
    std::u16string error;
    if (!CatalogCreate::create(request, &report, &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(report.configurationCreated);
    CHECK_EQ(report.tableName, u"_Reference5");
    CHECK_EQ(report.tableNumber, 5u);
    CHECK_EQ(report.cachesReset, 0u);

    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(database->findTable(u"_Reference5") != nullptr);

    // Дерево Конфигуратора: конфигурация и её справочник читаются тем же
    // Reader, что открывает базу после записи.
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(file.path(), &error);
    CHECK(reader != nullptr);
    if (reader == nullptr) {
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(reader->configuration().name == u"Конфигурация");
    const v8::metadata::cf::Object* written = nullptr;
    for (const v8::metadata::cf::Category& category : reader->configuration().categories) {
        if (category.typeTitle != u"Справочник") {
            continue;
        }
        for (const v8::metadata::cf::Object& object : category.objects) {
            if (object.name == u"СправочникGUI") {
                written = &object;
            }
        }
    }
    CHECK(written != nullptr);
    if (written != nullptr) {
        CHECK_EQ(written->guid, report.uuid);
    }
}