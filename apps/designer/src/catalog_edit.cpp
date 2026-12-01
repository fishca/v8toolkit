#include "catalog_edit.h"

#include <memory>
#include <system_error>
#include <utility>

#include "catalog_create.h"
#include "v8/base/string_utils.h"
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

bool CatalogEdit::update(const Request& request, Report* report, std::u16string* error) {
    if (error != nullptr) {
        error->clear();
    }
    const std::filesystem::path database = CatalogCreate::databasePath(request.path);
    if (database.empty()) {
        setError(error, u"Правка справочника поддерживается только для файловой базы 1CD: «" +
                            request.path.u16string() + u"» не файл 1CD");
        return false;
    }
    if (!request.name.has_value() && !request.synonym.has_value() &&
        !request.comment.has_value() && !request.objectPresentation.has_value() &&
        !request.extendedObjectPresentation.has_value() &&
        !request.listPresentation.has_value() &&
        !request.extendedListPresentation.has_value() && !request.explanation.has_value()) {
        setError(error, u"Не указано, что менять: имя, синоним, комментарий или свойства объекта");
        return false;
    }
    if (request.name.has_value() && !v8::metadata::isValidCatalogName(*request.name, error)) {
        return false;
    }

    v8::storage::WriteOptions options;
    options.backup = request.backup;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, error);
    if (editor == nullptr) {
        return false;
    }

    v8::metadata::CatalogUpdate update;
    update.object = request.object;
    update.name = request.name;
    update.synonym = request.synonym;
    update.comment = request.comment;
    update.objectPresentation = request.objectPresentation;
    update.extendedObjectPresentation = request.extendedObjectPresentation;
    update.listPresentation = request.listPresentation;
    update.extendedListPresentation = request.extendedListPresentation;
    update.explanation = request.explanation;
    v8::metadata::CatalogUpdateResult written;
    if (!v8::metadata::updateCatalog(*editor, update, &written, error)) {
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
        report->oldName = written.oldName;
        report->name = written.name;
        report->synonym = written.synonym;
        report->comment = written.comment;
        report->objectPresentation = written.objectPresentation;
        report->extendedObjectPresentation = written.extendedObjectPresentation;
        report->listPresentation = written.listPresentation;
        report->extendedListPresentation = written.extendedListPresentation;
        report->explanation = written.explanation;
        report->backupPath = request.backup ? newestBackup(database) : std::filesystem::path();
    }
    return true;
}
