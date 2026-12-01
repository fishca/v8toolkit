#include "catalog_create.h"

#include <memory>
#include <system_error>
#include <utility>

#include "v8/base/string_utils.h"
#include "v8/metadata/cf_source.h"
#include "v8/storage/database_writer.h"

namespace {

void setError(std::u16string* error, std::u16string text) {
    if (error != nullptr) {
        *error = std::move(text);
    }
}

/// Резервная копия, которую оставил `PageStore::commit`: имя —
/// `<файл>.bak-YYYYmmdd-HHMMSS`.  Отметка времени растёт, поэтому достаточно
/// лексикографически наибольшего имени: файл только что создан этой записью.
std::filesystem::path newestBackup(const std::filesystem::path& database) {
    const std::u16string prefix = database.filename().u16string() + u".bak-";
    const std::filesystem::path folder =
        database.parent_path().empty() ? std::filesystem::path(u".") : database.parent_path();
    std::error_code ignored;
    std::filesystem::directory_iterator iterator(folder, ignored);
    if (ignored) {
        return {};
    }
    std::filesystem::path newest;
    for (; iterator != std::filesystem::directory_iterator(); iterator.increment(ignored)) {
        if (ignored) {
            break;
        }
        const std::u16string name = iterator->path().filename().u16string();
        if (name.size() <= prefix.size() || name.compare(0, prefix.size(), prefix) != 0) {
            continue;
        }
        if (newest.empty() || name > newest.filename().u16string()) {
            newest = iterator->path();
        }
    }
    return newest;
}

} // namespace

std::filesystem::path CatalogCreate::databasePath(const std::filesystem::path& path) {
    std::u16string resolveError;
    const std::filesystem::path database =
        v8::metadata::cf::resolveFileInfobasePath(path, &resolveError);
    if (database.empty()) {
        return {};
    }
    if (!v8::base::equalsIgnoreCase(database.extension().u16string(), u".1CD")) {
        return {};
    }
    return database;
}

bool CatalogCreate::create(const Request& request, Report* report, std::u16string* error) {
    if (error != nullptr) {
        error->clear();
    }
    const std::filesystem::path database = databasePath(request.path);
    if (database.empty()) {
        setError(error, u"Запись справочника поддерживается только для файловой базы 1CD: «" +
                            request.path.u16string() + u"» не файл 1CD");
        return false;
    }
    // Имя проверяется до открытия базы: диалог не должен закрывать базу ради
    // ошибки, которую видно сразу.
    if (!v8::metadata::isValidCatalogName(request.name, error)) {
        return false;
    }

    v8::storage::WriteOptions options;
    options.backup = request.backup;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, error);
    if (editor == nullptr) {
        return false;
    }

    v8::metadata::CatalogDraft draft;
    draft.name = request.name;
    v8::metadata::CatalogWriteResult written;
    if (!v8::metadata::applyEmptyCatalog(*editor, draft, &written, error)) {
        editor->discard();
        return false;
    }
    if (!editor->save(error)) {
        editor->discard();
        return false;
    }

    if (report != nullptr) {
        report->databasePath = database;
        report->uuid = written.uuid;
        report->tableName = written.tableName;
        report->tableNumber = written.tableNumber;
        report->cachesReset = written.cachesReset;
        report->configurationCreated = written.configurationCreated;
        report->backupPath = request.backup ? newestBackup(database) : std::filesystem::path();
    }
    return true;
}
