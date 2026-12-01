#include "v8/metadata/cf_source.h"

#include <cstring>
#include <fstream>
#include <map>
#include <optional>
#include <utility>

#include "v8/base/string_utils.h"
#include "v8/storage/container.h"
#include "v8/storage/database.h"
#include "v8/storage/inflate.h"

namespace v8::metadata::cf {
namespace {

/// The same ceiling `storage::Container` uses for one element: a corrupted or
/// hostile stream must not exhaust memory.
constexpr std::size_t kMaxPayload = v8::storage::kDefaultInflateLimit;

/// "1CDBMSV8" opens every file infobase, both the 8.0 - 8.2.14 and the 8.3.8
/// layouts.
constexpr char kDatabaseSignature[] = "1CDBMSV8";
constexpr std::size_t kDatabaseSignatureSize = 8;

void setError(std::u16string* error, std::u16string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
}

std::u16string elementError(std::u16string_view name) {
    return u"Элемент «" + std::u16string(name) + u"» не найден";
}

/// A `1C:V8` container: every element is a catalog entry whose block chain is
/// deflate-compressed.
class ContainerSource final : public Source {
public:
    static std::unique_ptr<Source> open(const std::filesystem::path& path, std::u16string* error) {
        std::unique_ptr<v8::storage::Container> container =
            v8::storage::Container::open(path, error);
        if (container == nullptr) {
            return nullptr;
        }
        return std::unique_ptr<Source>(new ContainerSource(std::move(container)));
    }

    bool exists(std::u16string_view name) const override {
        return container_->find(name) != nullptr;
    }

    bool read(std::u16string_view name, std::vector<std::uint8_t>* payload,
              std::u16string* error) const override {
        payload->clear();
        const v8::storage::ContainerElement* element = container_->find(name);
        if (element == nullptr) {
            setError(error, elementError(name));
            return false;
        }
        return container_->readPayload(*element, *payload, nullptr, error);
    }

    std::size_t elementCount() const override {
        return container_->elements().size();
    }

    std::u16string formatLabel() const override {
        return v8::storage::containerFormatName(container_->info().format);
    }

    int formatVersion() const override {
        return container_->info().format == v8::storage::ContainerFormat::Format16 ? 16 : 15;
    }

    std::uint64_t fileSize() const override {
        return container_->info().file_size;
    }

private:
    explicit ContainerSource(std::unique_ptr<v8::storage::Container> container)
        : container_(std::move(container)) {}

    std::unique_ptr<v8::storage::Container> container_;
};

/// The table that holds the current configuration: the staged `CONFIGSAVE`
/// while it has live rows, otherwise the applied `CONFIG`.
const v8::storage::Table* currentConfigTable(const v8::storage::Database& database) {
    const v8::storage::Table* staged = database.findTable(u"CONFIGSAVE");
    if (staged != nullptr) {
        for (std::uint32_t record = 0; record < staged->recordCount(); ++record) {
            v8::storage::Record row;
            if (staged->readRecord(record, row, nullptr) && !row.deleted) {
                return staged;
            }
        }
    }
    return database.findTable(u"CONFIG");
}

/// The current configuration of a file infobase.  `CONFIG` holds the applied
/// copy and `CONFIGSAVE` the staged one; Designer treats the staged copy as the
/// current configuration while it has live rows (that is how a saved but not
/// applied configuration is stored, ADR-0030), so this source prefers it.
class DatabaseSource final : public Source {
public:
    static std::unique_ptr<Source> open(const std::filesystem::path& path, std::u16string* error) {
        std::unique_ptr<v8::storage::Database> database = v8::storage::Database::open(path, error);
        if (database == nullptr) {
            return nullptr;
        }

        const v8::storage::Table* config = currentConfigTable(*database);
        if (config == nullptr) {
            setError(error, u"В базе нет таблицы CONFIG — конфигурация не найдена");
            return nullptr;
        }

        std::size_t nameIndex = config->fields().size();
        std::size_t dataIndex = config->fields().size();
        for (std::size_t i = 0; i < config->fields().size(); ++i) {
            if (v8::base::equalsIgnoreCase(config->fields()[i].name, u"FILENAME")) {
                nameIndex = i;
            }
            if (v8::base::equalsIgnoreCase(config->fields()[i].name, u"BINARYDATA")) {
                dataIndex = i;
            }
        }
        if (nameIndex == config->fields().size() || dataIndex == config->fields().size()) {
            setError(error, u"В таблице CONFIG нет полей FILENAME и BINARYDATA");
            return nullptr;
        }

        std::unique_ptr<DatabaseSource> source(
            new DatabaseSource(std::move(database), config, nameIndex, dataIndex));
        if (!source->indexRows(error)) {
            return nullptr;
        }
        return source;
    }

    bool exists(std::u16string_view name) const override {
        return rows_.find(v8::base::foldCase(name)) != rows_.end();
    }

    bool read(std::u16string_view name, std::vector<std::uint8_t>* payload,
              std::u16string* error) const override {
        payload->clear();
        const auto row = rows_.find(v8::base::foldCase(name));
        if (row == rows_.end()) {
            setError(error, elementError(name));
            return false;
        }

        v8::storage::Record record;
        if (!table_->readRecord(row->second, record, error)) {
            return false;
        }
        if (dataIndex_ >= record.values.size()) {
            setError(error, u"Строка CONFIG элемента «" + std::u16string(name) +
                                u"» короче описания таблицы");
            return false;
        }

        const v8::storage::Value& value = record.values[dataIndex_];
        std::vector<std::uint8_t> raw;
        switch (value.kind) {
        case v8::storage::ValueKind::Memo:
        case v8::storage::ValueKind::Text:
        case v8::storage::ValueKind::Image:
            if (!table_->readBlob(value.blob, raw, error)) {
                return false;
            }
            break;
        case v8::storage::ValueKind::Binary:
            raw = value.bytes;
            break;
        case v8::storage::ValueKind::Null:
            return true;
        default:
            setError(error, u"Поле BINARYDATA элемента «" + std::u16string(name) +
                                u"» имеет неожиданный тип");
            return false;
        }

        if (raw.empty()) {
            return true;
        }
        // Configuration files are stored exactly as in a container: a raw
        // DEFLATE stream.  A stored (uncompressed) payload is unusual but
        // legal, so it is passed through unchanged.
        if (std::optional<std::vector<std::uint8_t>> inflated =
                v8::storage::inflateRaw(raw, kMaxPayload, nullptr)) {
            *payload = std::move(*inflated);
            return true;
        }
        if (std::optional<std::vector<std::uint8_t>> wrapped =
                v8::storage::inflateZlib(raw, kMaxPayload, nullptr)) {
            *payload = std::move(*wrapped);
            return true;
        }
        *payload = std::move(raw);
        return true;
    }

    std::size_t elementCount() const override {
        return rows_.size();
    }

    std::u16string formatLabel() const override {
        return u"1CD " + database_->info().versionText;
    }

    int formatVersion() const override {
        // A file infobase has no container; the version of the database format
        // is reported through formatLabel() instead.
        return 0;
    }

    std::uint64_t fileSize() const override {
        return database_->info().fileSize;
    }

private:
    DatabaseSource(std::unique_ptr<v8::storage::Database> database, const v8::storage::Table* table,
                   std::size_t nameIndex, std::size_t dataIndex)
        : database_(std::move(database)), table_(table), nameIndex_(nameIndex),
          dataIndex_(dataIndex) {}

    bool indexRows(std::u16string* error) {
        std::u16string message;
        for (std::uint32_t index = 0; index < table_->recordCount(); ++index) {
            v8::storage::Record record;
            if (!table_->readRecord(index, record, &message)) {
                setError(error, u"Не удалось прочитать таблицу CONFIG: " + message);
                return false;
            }
            if (record.deleted || nameIndex_ >= record.values.size()) {
                continue;
            }
            const std::u16string& name = record.values[nameIndex_].text;
            if (name.empty()) {
                continue;
            }
            rows_.emplace(v8::base::foldCase(name), index);
        }
        return true;
    }

    std::unique_ptr<v8::storage::Database> database_;
    const v8::storage::Table* table_ = nullptr;
    std::size_t nameIndex_ = 0;
    std::size_t dataIndex_ = 0;
    std::map<std::u16string, std::uint32_t> rows_;
};

} // namespace

std::filesystem::path resolveFileInfobasePath(const std::filesystem::path& path,
                                              std::u16string* error) {
    if (error != nullptr) {
        error->clear();
    }

    std::error_code ignored;
    if (!std::filesystem::is_directory(path, ignored) || ignored) {
        return path;
    }

    std::filesystem::path dataFile;
    std::filesystem::directory_iterator iterator(path, ignored);
    if (!ignored) {
        for (const std::filesystem::directory_entry& entry : iterator) {
            if (!entry.is_regular_file(ignored) || ignored) {
                ignored.clear();
                continue;
            }
            if (v8::base::equalsIgnoreCase(entry.path().filename().u16string(),
                                           kFileInfobaseDataName)) {
                dataFile = entry.path();
                break;
            }
        }
    }

    if (dataFile.empty()) {
        setError(error, u"В папке «" + path.u16string() + u"» нет файла " +
                            std::u16string(kFileInfobaseDataName) +
                            u" — это не папка файловой базы 1С");
    }
    return dataFile;
}

std::unique_ptr<Source> openContainerSource(const std::filesystem::path& path,
                                            std::u16string* error) {
    return ContainerSource::open(path, error);
}

std::unique_ptr<Source> openDatabaseSource(const std::filesystem::path& path,
                                           std::u16string* error) {
    return DatabaseSource::open(path, error);
}

std::unique_ptr<Source> openSource(const std::filesystem::path& path, std::u16string* error) {
    // Файловая база адресуется папкой: внутри неё лежит 1Cv8.1CD вместе с
    // журналом и служебными файлами.
    std::u16string resolveError;
    const std::filesystem::path databasePath = resolveFileInfobasePath(path, &resolveError);
    if (databasePath.empty()) {
        setError(error, resolveError);
        return nullptr;
    }

    char signature[kDatabaseSignatureSize] = {};
    std::ifstream stream(databasePath, std::ios::binary);
    if (stream.is_open()) {
        stream.read(signature, static_cast<std::streamsize>(sizeof(signature)));
    }
    if (stream.gcount() == static_cast<std::streamsize>(sizeof(signature)) &&
        std::memcmp(signature, kDatabaseSignature, sizeof(signature)) == 0) {
        return openDatabaseSource(databasePath, error);
    }
    return openContainerSource(databasePath, error);
}

} // namespace v8::metadata::cf
