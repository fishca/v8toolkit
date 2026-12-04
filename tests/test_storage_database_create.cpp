#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "test_framework.h"
#include "v8/base/string_utils.h"
#include "v8/metadata/config_writer.h"
#include "v8/storage/database.h"
#include "v8/storage/database_create.h"
#include "v8/storage/database_writer.h"
#include "v8/storage/inflate.h"

namespace {

using v8::storage::Database;
using v8::storage::Record;
using v8::storage::Table;
using v8::storage::Value;

/// Временная папка, в которой создаётся файловая база: `1Cv8.1CD` живёт в
/// каталоге базы, как у 1С.
class TempFolder {
public:
    TempFolder() {
        static int counter = 0;
        path_ = std::filesystem::temp_directory_path() /
                ("v8toolkit-create-" + std::to_string(++counter));
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
        std::filesystem::create_directories(path_);
    }
    ~TempFolder() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;

    std::filesystem::path databasePath() const {
        return path_ / "1Cv8.1CD";
    }

private:
    std::filesystem::path path_;
};

const Value* valueOf(const Table& table, const Record& record, std::u16string_view name) {
    for (std::size_t i = 0; i < table.fields().size() && i < record.values.size(); ++i) {
        if (table.fields()[i].name == name) {
            return &record.values[i];
        }
    }
    return nullptr;
}

/// Живые строки таблицы (`Record::deleted` у служебной записи 0).
std::vector<Record> liveRecords(const Table& table) {
    std::vector<Record> rows;
    std::u16string error;
    for (std::uint32_t i = 0; i < table.recordCount(); ++i) {
        Record record;
        if (!table.readRecord(i, record, &error)) {
            continue;
        }
        if (!record.deleted) {
            rows.push_back(std::move(record));
        }
    }
    return rows;
}

void checkCreateFailure(const std::filesystem::path& path) {
    CHECK(false);
    std::cerr << "  база не создана: " << v8::base::toUtf8(path.u16string()) << '\n';
}

} // namespace

V8_TEST(storage_create_empty_database_has_platform_shape) {
    TempFolder folder;
    const std::filesystem::path path = folder.databasePath();
    std::u16string error;
    if (!v8::storage::createEmptyDatabase(path, &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    const std::unique_ptr<Database> database = Database::open(path, &error);
    if (database == nullptr) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }

    // Таблиц 66 — ровно те, что платформа 8.3.27 пишет в новую базу
    // (снято в libs/storage/src/empty_base_content.cpp, ADR-0084).
    CHECK_EQ(database->tables().size(), 66u);
    CHECK(database->info().format == v8::storage::DatabaseFormat::Version8_3_8);
    CHECK_EQ(database->info().pageSize, 8192u);
    CHECK(database->info().locale == u"ru_RU");

    // Конфигурации нет: CONFIG и CONFIGSAVE пусты, как у платформы.
    const Table* config = database->findTable(u"CONFIG");
    const Table* configSave = database->findTable(u"CONFIGSAVE");
    CHECK(config != nullptr);
    CHECK(configSave != nullptr);
    if (config != nullptr && configSave != nullptr) {
        CHECK_EQ(config->recordCount(), 0u);
        CHECK_EQ(configSave->recordCount(), 0u);
    }

    // IBVERSION: служебная запись + одна живая со версией раскладки.
    const Table* ibVersion = database->findTable(u"IBVERSION");
    CHECK(ibVersion != nullptr);
    if (ibVersion != nullptr) {
        CHECK_EQ(ibVersion->recordCount(), 2u);
        const std::vector<Record> rows = liveRecords(*ibVersion);
        CHECK_EQ(rows.size(), 1u);
        if (rows.size() == 1) {
            const Value* version = valueOf(*ibVersion, rows[0], u"IBVERSION");
            const Value* required = valueOf(*ibVersion, rows[0], u"PLATFORMVERSIONREQ");
            CHECK(version != nullptr && version->text == u"7");
            CHECK(required != nullptr && required->text == u"80313");
        }
    }

    // PARAMS: шесть файлов базы, которые платформа создаёт при создании.
    const Table* params = database->findTable(u"PARAMS");
    CHECK(params != nullptr);
    if (params != nullptr) {
        const std::vector<Record> rows = liveRecords(*params);
        CHECK_EQ(rows.size(), 6u);
        std::vector<std::u16string> names;
        for (const Record& row : rows) {
            if (const Value* name = valueOf(*params, row, u"FILENAME")) {
                names.push_back(name->text);
            }
        }
        const auto hasName = [&names](std::u16string_view wanted) {
            for (const std::u16string& name : names) {
                if (name == wanted) {
                    return true;
                }
            }
            return false;
        };
        CHECK(hasName(u"locale.inf"));
        CHECK(hasName(u"log.inf"));
        CHECK(hasName(u"evlogparams.inf"));
        CHECK(hasName(u"ibparams.inf"));
        CHECK(hasName(u"DBNames"));
        CHECK(hasName(u"DBNamesVersion-DBNames"));
        // DBNames новой базы: внешний счётчик 52 и столько же элементов.
        std::vector<std::uint8_t> dbNames;
        for (const Record& row : rows) {
            const Value* name = valueOf(*params, row, u"FILENAME");
            const Value* data = valueOf(*params, row, u"BINARYDATA");
            if (name == nullptr || data == nullptr || name->text != u"DBNames" ||
                !params->readBlob(data->blob, dbNames, &error)) {
                continue;
            }
            // DBNames платформа хранит сжатым; читаем через inflate, как
            // платформа, и проверяем внешний счётчик таблиц.
            const std::optional<std::vector<std::uint8_t>> unpacked = v8::storage::inflateRaw(
                dbNames, v8::storage::kDefaultInflateLimit, nullptr);
            const std::vector<std::uint8_t>& textBytes =
                unpacked.has_value() ? *unpacked : dbNames;
            const bool hasBom = textBytes.size() >= 3 && textBytes[0] == 0xEF &&
                                textBytes[1] == 0xBB && textBytes[2] == 0xBF;
            CHECK(hasBom);
            const std::string text(reinterpret_cast<const char*>(textBytes.data()),
                                   textBytes.size());
            CHECK(text.find("{52,") != std::string::npos);
            CHECK(text.find("\"UsersWorkHistory\"") != std::string::npos);
        }
    }

    // DBSCHEMA и SCHEMASTORAGE несут один и тот же текст схемы.
    const Table* schema = database->findTable(u"DBSCHEMA");
    const Table* storage = database->findTable(u"SCHEMASTORAGE");
    CHECK(schema != nullptr);
    CHECK(storage != nullptr);
    if (schema != nullptr && storage != nullptr) {
        const std::vector<Record> schemaRows = liveRecords(*schema);
        const std::vector<Record> storageRows = liveRecords(*storage);
        CHECK_EQ(schemaRows.size(), 1u);
        CHECK_EQ(storageRows.size(), 1u);
        if (schemaRows.size() == 1 && storageRows.size() == 1) {
            const Value* current = valueOf(*storage, storageRows[0], u"CURRENTSCHEMA");
            const Value* serialized = valueOf(*schema, schemaRows[0], u"SERIALIZEDDATA");
            CHECK(current != nullptr);
            CHECK(serialized != nullptr);
            std::vector<std::uint8_t> schemaText;
            std::vector<std::uint8_t> storageText;
            if (serialized != nullptr && schema->readBlob(serialized->blob, schemaText, &error) &&
                current != nullptr && storage->readBlob(current->blob, storageText, &error)) {
                CHECK(!schemaText.empty());
                CHECK(schemaText == storageText);
                const std::string text(reinterpret_cast<const char*>(schemaText.data()),
                                       schemaText.size());
                CHECK(text.find("\"STTSettings\"") != std::string::npos);
            }
            const Value* id = valueOf(*storage, storageRows[0], u"SCHEMAID");
            const Value* status = valueOf(*storage, storageRows[0], u"STATUS");
            CHECK(id != nullptr && id->text == u"0");
            CHECK(status != nullptr && status->text == u"100");
        }
    }
}

V8_TEST(storage_create_empty_database_passes_verify) {
    TempFolder folder;
    const std::filesystem::path path = folder.databasePath();
    std::u16string error;
    if (!v8::storage::createEmptyDatabase(path, &error)) {
        checkCreateFailure(path);
        return;
    }
    std::vector<std::u16string> problems;
    if (!v8::storage::verifyDatabase(path, true, problems, &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    for (const std::u16string& problem : problems) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(problem) << '\n';
    }
    CHECK_EQ(problems.size(), 0u);
}

V8_TEST(storage_create_empty_database_refuses_existing_file) {
    TempFolder folder;
    const std::filesystem::path path = folder.databasePath();
    std::u16string error;
    CHECK(v8::storage::createEmptyDatabase(path, &error));
    error.clear();
    CHECK(!v8::storage::createEmptyDatabase(path, &error));
    CHECK(error.find(u"уже существует") != std::u16string::npos);
    // Чужой файл не тронут: он по-прежнему открывается как база.
    const std::unique_ptr<Database> database = Database::open(path, &error);
    CHECK(database != nullptr);
}

V8_TEST(storage_create_empty_database_accepts_first_catalog) {
    TempFolder folder;
    const std::filesystem::path path = folder.databasePath();
    std::u16string error;
    if (!v8::storage::createEmptyDatabase(path, &error)) {
        checkCreateFailure(path);
        return;
    }

    // Конфигурации в базе нет; своё применение (ADR-0033) создаёт её и
    // справочник — как «Добавить справочник…» в конфигураторе.
    v8::storage::WriteOptions options;
    options.backup = false;
    std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (editor == nullptr) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    v8::metadata::CatalogDraft draft;
    draft.name = u"Товары";
    v8::metadata::CatalogWriteResult result;
    if (!v8::metadata::applyEmptyCatalog(*editor, draft, &result, &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(result.configurationCreated);
    CHECK(result.tableName == u"_Reference53");
    CHECK(editor->save(&error));

    // Справочник и его таблица на месте, конфигурация записана.
    std::unique_ptr<Database> database = Database::open(path, &error);
    if (database == nullptr) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(database->findTable(u"_Reference53") != nullptr);
    const Table* config = database->findTable(u"CONFIG");
    CHECK(config != nullptr);
    if (config != nullptr) {
        // Пять файлов первой конфигурации (ADR-0033) плюс файл справочника.
        CHECK_EQ(liveRecords(*config).size(), 6u);
    }
    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(path, true, problems, &error));
    CHECK_EQ(problems.size(), 0u);
}
