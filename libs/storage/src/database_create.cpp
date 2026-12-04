#include "v8/storage/database_create.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "empty_base_content.h"
#include "object_writer.h"
#include "page_store.h"
#include "v8/base/guid.h"
#include "v8/base/string_utils.h"
#include "v8/storage/bytes.h"
#include "v8/storage/database_writer.h"
#include "v8/storage/deflate.h"

namespace v8::storage {
namespace {

/// Раскладка, по которой снято содержимое: 8.3.8, страница 8 КиБ — такую базу
/// создаёт платформа 8.3.27 (ADR-0084).
constexpr std::uint32_t kPageSize = 8192;
constexpr std::uint32_t kHeaderPage = 0;
constexpr std::uint32_t kFreePage = 1;
constexpr std::uint32_t kRootObjectPage = 2;
constexpr std::uint32_t kRootCatalogChunk = 1;
constexpr std::size_t kRootLocaleSize = 32;
constexpr std::size_t kBlobChunkSize = 256;
constexpr std::uint8_t kBom[] = {0xEF, 0xBB, 0xBF};

constexpr std::uint8_t kObjectSignature0 = 0x1C;
constexpr std::uint8_t kObjectSignature1 = 0xFD;
constexpr std::uint8_t kFreeSignature1 = 0xFF;

std::u16string ascii(std::string_view text) {
    return std::u16string(text.begin(), text.end());
}

bool setError(std::u16string* error, std::u16string text) {
    if (error != nullptr) {
        *error = std::move(text);
    }
    return false;
}

void putU16(std::span<std::uint8_t> bytes, std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value & 0xFF);
    bytes[offset + 1] = static_cast<std::uint8_t>(value >> 8);
}

void putU32(std::span<std::uint8_t> bytes, std::size_t offset, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        bytes[offset + static_cast<std::size_t>(shift / 8)] =
            static_cast<std::uint8_t>(value >> shift);
    }
}

/// Текст файла PARAMS так, как платформа его хранит: с BOM.
std::vector<std::uint8_t> withBom(std::string_view text) {
    std::vector<std::uint8_t> out(sizeof(kBom) + text.size());
    std::memcpy(out.data(), kBom, sizeof(kBom));
    std::memcpy(out.data() + sizeof(kBom), text.data(), text.size());
    return out;
}

std::string substitute(std::string_view text, std::string_view token, std::string_view value) {
    std::string out(text);
    const std::size_t position = out.find(token);
    if (position != std::string::npos) {
        out.replace(position, token.size(), value);
    }
    return out;
}

std::u16string nowText() {
    const std::time_t moment = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &moment);
#else
    localtime_r(&moment, &local);
#endif
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d %02d:%02d:%02d",
                  local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour,
                  local.tm_min, local.tm_sec);
    return ascii(buffer);
}

/// Число, которое платформа генерирует для `ibparams.inf` отдельно для каждой
/// базы: в снятом образце это произвольное 64-битное значение.
std::uint64_t randomBaseId() {
    std::random_device device;
    std::mt19937_64 generator(device());
    std::uniform_int_distribution<std::uint64_t> distribution(
        1'000'000'000'000'000'000ull, 9'223'372'036'854'775'807ull);
    return distribution(generator);
}

const detail::ParamsFileSpec* findParamsFile(std::string_view name) {
    for (std::size_t i = 0; i < detail::kEmptyBaseParamsFileCount; ++i) {
        if (name == detail::kEmptyBaseParamsFiles[i].name) {
            return &detail::kEmptyBaseParamsFiles[i];
        }
    }
    return nullptr;
}

/// Один файл `PARAMS` со всеми значениями, которые нужны строке таблицы.
struct ParamsFile {
    std::u16string name;
    std::vector<std::uint8_t> payload;
    std::size_t dataSize = 0;
};

/// Собирает шесть файлов `PARAMS`; три из них уникальны для каждой базы.
std::vector<ParamsFile> buildParamsFiles() {
    std::vector<ParamsFile> files;
    const auto add = [&files](std::u16string name, std::vector<std::uint8_t> plain,
                              bool compressed) {
        ParamsFile file;
        file.dataSize = plain.size();
        file.name = std::move(name);
        file.payload = compressed ? deflateStored(plain) : std::move(plain);
        files.push_back(std::move(file));
    };
    const auto constant = [](std::string_view name) -> std::string {
        const detail::ParamsFileSpec* spec = findParamsFile(name);
        return spec == nullptr ? std::string() : std::string(spec->text);
    };
    const auto constantCompressed = [](std::string_view name) -> bool {
        const detail::ParamsFileSpec* spec = findParamsFile(name);
        return spec != nullptr && spec->compressed;
    };

    add(u"locale.inf", withBom(constant("locale.inf")), constantCompressed("locale.inf"));
    const v8::base::Guid logGuid = v8::base::Guid::generate();
    add(u"log.inf",
        withBom(substitute(detail::kEmptyBaseLogInfoTemplate, "@GUID@", logGuid.toAsciiString())),
        false);
    add(u"evlogparams.inf", withBom(constant("evlogparams.inf")),
        constantCompressed("evlogparams.inf"));
    add(u"ibparams.inf",
        withBom(substitute(detail::kEmptyBaseIbParamsTemplate, "@U64@",
                           std::to_string(randomBaseId()))),
        false);
    add(u"DBNames", withBom(constant("DBNames")), constantCompressed("DBNames"));
    const v8::base::Guid namesGuid = v8::base::Guid::generate();
    add(u"DBNamesVersion-DBNames",
        withBom(substitute(detail::kEmptyBaseDbNamesVersionTemplate, "@GUID@",
                           namesGuid.toAsciiString())),
        false);
    return files;
}

/// Готовит объекты таблиц: дескрипторы из снятого содержимого и их индексы.
bool createTables(DatabaseEditor& editor, std::u16string* error) {
    for (std::size_t i = 0; i < detail::kEmptyBaseTableCount; ++i) {
        const detail::TableSpec& content = detail::kEmptyBaseTables[i];
        NewTableSpec spec;
        spec.descriptor = v8::base::fromUtf8(content.descriptor);
        spec.withBlobFile = content.hasBlobFile;
        spec.indexes.reserve(content.indexCount);
        for (std::size_t k = 0; k < content.indexCount; ++k) {
            const detail::TableIndexSpec& index =
                detail::kEmptyBaseIndexes[content.firstIndex + k];
            NewTableIndex item;
            item.keyLength = index.keyLength;
            item.unique = index.unique;
            spec.indexes.push_back(item);
        }
        TableLocations locations;
        if (!editor.createTable(spec, &locations, error)) {
            return false;
        }
    }
    return true;
}

/// Добавляет строку-файл в `PARAMS` и её BLOB.
bool appendParamsRow(DatabaseEditor& editor, const ParamsFile& file,
                     const std::u16string& timestamp, std::u16string* error) {
    FieldValues values;
    values.emplace_back(u"FILENAME", file.name);
    values.emplace_back(u"CREATION", timestamp);
    values.emplace_back(u"MODIFIED", timestamp);
    values.emplace_back(u"ATTRIBUTES", u"0");
    values.emplace_back(u"DATASIZE", ascii(std::to_string(file.dataSize)));
    values.emplace_back(u"PARTNO", u"0");
    std::uint32_t record = 0;
    if (!editor.appendRecord(u"PARAMS", values, &record, error)) {
        return false;
    }
    return editor.setBlob(u"PARAMS", record, u"BINARYDATA", file.payload, error);
}

/// Заполняет таблицы, которые новая база несёт непустыми: `IBVERSION`,
/// `PARAMS`, `DBSCHEMA` и `SCHEMASTORAGE`.  Остальные остаются без строк, как
/// у платформы.
bool fillContent(DatabaseEditor& editor, std::u16string* error) {
    std::uint32_t record = 0;
    if (!editor.appendRecord(
            u"IBVERSION",
            {{u"IBVERSION", u"7"}, {u"PLATFORMVERSIONREQ", u"80313"}}, &record, error)) {
        return false;
    }
    const std::u16string timestamp = nowText();
    for (const ParamsFile& file : buildParamsFiles()) {
        if (!appendParamsRow(editor, file, timestamp, error)) {
            return false;
        }
    }

    const auto schema =
        std::span<const std::uint8_t>(kBom, sizeof(kBom));
    std::vector<std::uint8_t> schemaPayload(schema.size() + detail::kEmptyBaseSchemaSize);
    std::memcpy(schemaPayload.data(), schema.data(), schema.size());
    std::memcpy(schemaPayload.data() + schema.size(), detail::kEmptyBaseSchemaText,
                detail::kEmptyBaseSchemaSize);
    std::vector<std::uint8_t> generation(detail::kEmptyBaseSchemaGenerationSize + sizeof(kBom));
    std::memcpy(generation.data(), kBom, sizeof(kBom));
    std::memcpy(generation.data() + sizeof(kBom), detail::kEmptyBaseSchemaGenerationText,
                detail::kEmptyBaseSchemaGenerationSize);

    if (!editor.appendRecord(u"DBSCHEMA", {}, &record, error)) {
        return false;
    }
    if (!editor.setBlob(u"DBSCHEMA", record, u"SERIALIZEDDATA", schemaPayload, error)) {
        return false;
    }
    if (!editor.appendRecord(u"SCHEMASTORAGE", {{u"SCHEMAID", u"0"}, {u"STATUS", u"100"}},
                             &record, error)) {
        return false;
    }
    if (!editor.setBlob(u"SCHEMASTORAGE", record, u"CURRENTSCHEMA", schemaPayload, error)) {
        return false;
    }
    if (!editor.setBlob(u"SCHEMASTORAGE", record, u"NEWGENCREATED", generation, error)) {
        return false;
    }
    return editor.setBlob(u"SCHEMASTORAGE", record, u"NEWGENDROPPED", generation, error);
}

/// Каркас базы: заголовок, объект свободных страниц и корневой объект с пустым
/// каталогом таблиц (1cd-format.md §3–§5).  Таблицы добавляет `DatabaseEditor`.
bool writeSkeleton(const std::filesystem::path& path, std::u16string* error) {
    const std::filesystem::path working(path.string() + ".v8tool-new");
    const std::shared_ptr<PageStore> store =
        PageStore::createBlank(path, working, kPageSize, 3, error);
    if (!store) {
        return false;
    }

    std::vector<std::uint8_t> rootStream(2 * kBlobChunkSize, std::uint8_t{0});
    const std::size_t catalog = kRootCatalogChunk * kBlobChunkSize;
    // Блок 0 — резерв, блок 1 — каталог: локаль «ru_RU» и число таблиц (0).
    putU32(rootStream, catalog, 0);                 // следующего блока нет
    putU16(rootStream, catalog + 4, kRootLocaleSize + 4); // длина каталога
    std::memcpy(rootStream.data() + catalog + 6, "ru_RU", 5);
    ObjectWriter writer(store);
    if (!writer.writeAll(kRootObjectPage, rootStream, error)) {
        store->discard();
        return false;
    }
    if (!writer.syncHeaderPageCount(error)) {
        store->discard();
        return false;
    }

    std::vector<std::uint8_t> freePage(kPageSize, std::uint8_t{0});
    freePage[0] = kObjectSignature0;
    freePage[1] = kFreeSignature1;
    if (!store->writePage(kFreePage, freePage, error)) {
        store->discard();
        return false;
    }

    std::vector<std::uint8_t> header(kPageSize, std::uint8_t{0});
    std::memcpy(header.data(), "1CDBMSV8", 8);
    header[8] = 8;
    header[9] = 3;
    header[10] = 8;
    header[11] = 0;
    putU32(header, 12, static_cast<std::uint32_t>(store->pageCount()));
    putU32(header, 16, kFreePage);
    putU32(header, 20, kPageSize);
    if (!store->writePage(kHeaderPage, header, error)) {
        store->discard();
        return false;
    }
    if (!store->commit(false, error)) {
        store->discard();
        return false;
    }
    return true;
}

} // namespace

bool createEmptyDatabase(const std::filesystem::path& path, std::u16string* error) {
    std::error_code code;
    if (std::filesystem::exists(path, code)) {
        return setError(error, u"Файл базы уже существует: " + path.u16string());
    }
    // Относительное имя без каталога — это текущий каталог.
    const std::filesystem::path parent =
        path.has_parent_path() ? path.parent_path() : std::filesystem::path(u".");
    if (!std::filesystem::is_directory(parent, code)) {
        return setError(error, u"Каталог для новой базы не найден: " + parent.u16string());
    }

    // База собирается рядом и переименовывается только целиком: при ошибке в
    // каталоге не остаётся недописанного файла.
    const std::filesystem::path staging(path.string() + ".v8tool-create");
    const auto cleanup = [&staging, &path]() {
        std::error_code ignored;
        std::filesystem::remove(staging, ignored);
        std::filesystem::remove(staging.string() + ".v8tool-new", ignored);
        std::filesystem::remove(path, ignored);
    };
    std::filesystem::remove(staging, code);
    if (!writeSkeleton(staging, error)) {
        cleanup();
        return false;
    }

    WriteOptions options;
    options.backup = false;
    const std::unique_ptr<DatabaseEditor> editor =
        DatabaseEditor::open(staging, options, error);
    if (!editor) {
        cleanup();
        return false;
    }
    if (!createTables(*editor, error) || !fillContent(*editor, error) ||
        !editor->save(error)) {
        cleanup();
        return false;
    }
    editor->discard();

    std::filesystem::rename(staging, path, code);
    if (code) {
        cleanup();
        return setError(error, u"Не удалось переименовать новую базу в " + path.u16string() +
                                   u": " + v8::base::fromUtf8(code.message()));
    }
    return true;
}

} // namespace v8::storage
