#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "object_reader.h"
#include "object_writer.h"
#include "page_store.h"
#include "v8/storage/bytes.h"
#include "v8/storage/database.h"
#include "v8/storage/database_writer.h"
#include "v8/storage/free_pages.h"
#include "v8/storage/index.h"
#include "v8/storage/page_file.h"

namespace v8::storage {
namespace {

constexpr std::uint8_t kFreeSignature0 = 0x1C;
constexpr std::uint8_t kFreeSignature1 = 0xFF;
constexpr std::uint32_t kRootObjectPage = 2;
constexpr std::uint32_t kFreeObjectPage = 1;
/// Header page, free-page object and the root object are the first three
/// pages of a new file; everything else is appended.
constexpr std::uint32_t kInitialPages = 3;
constexpr std::size_t kDatabaseHeaderSize = 24;
constexpr std::size_t kBlobChunkSize = 256;
constexpr std::size_t kBlobChunkPayload = 250;

std::u16string ascii(std::string_view text) {
    return std::u16string(text.begin(), text.end());
}

void setError(std::u16string* error, std::u16string text) {
    if (error != nullptr) {
        *error = std::move(text);
    }
}

ObjectVersions versionsOf(std::span<const std::uint8_t> header) {
    ObjectVersions versions;
    versions.first = ByteReader::u32At(header, 4);
    versions.second = ByteReader::u32At(header, 8);
    versions.third = ByteReader::u32At(header, 12);
    return versions;
}

/// Reads a blob chain out of an object stream (see 1cd-format.md §4.6).
bool readBlobChain(std::span<const std::uint8_t> stream, std::uint32_t start,
                   std::vector<std::uint8_t>& out, std::u16string* error) {
    out.clear();
    std::uint32_t chunk = start;
    std::uint64_t guard = 0;
    while (chunk != 0) {
        if (++guard > 10'000'000) {
            setError(error, u"Цепочка BLOB зациклилась");
            return false;
        }
        const std::uint64_t offset = static_cast<std::uint64_t>(chunk) * kBlobChunkSize;
        if (offset + kBlobChunkSize > stream.size()) {
            setError(error, u"Ссылка на BLOB-блок за пределами объекта");
            return false;
        }
        const std::span<const std::uint8_t> record = stream.subspan(offset, kBlobChunkSize);
        const std::uint32_t next = ByteReader::u32At(record, 0);
        const std::uint32_t used = ByteReader::u16At(record, 4);
        if (used > kBlobChunkPayload) {
            setError(error, u"Блок BLOB содержит более 250 байт данных");
            return false;
        }
        out.insert(out.end(), record.begin() + 6, record.begin() + 6 + used);
        chunk = next;
    }
    return true;
}

void writeBlobChain(std::span<std::uint8_t> stream, std::uint32_t firstChunk,
                    std::span<const std::uint8_t> payload) {
    std::size_t offset = 0;
    std::uint32_t chunk = firstChunk;
    while (true) {
        const std::size_t used = std::min(kBlobChunkPayload, payload.size() - offset);
        const bool last = offset + used >= payload.size();
        std::span<std::uint8_t> record = stream.subspan(
            static_cast<std::size_t>(chunk) * kBlobChunkSize, kBlobChunkSize);
        ByteWriter::u32At(record, 0, last ? 0 : chunk + 1);
        ByteWriter::u16At(record, 4, static_cast<std::uint16_t>(used));
        std::memcpy(record.data() + 6, payload.data() + offset, used);
        if (last) {
            return;
        }
        offset += used;
        ++chunk;
    }
}

/// Finds the last `{"Files",d,b,i}` node of a table descriptor.
std::size_t filesNodePosition(std::string_view text) {
    return text.rfind("{\"Files\",");
}

bool parseFilesNode(std::string_view text, std::uint32_t* data, std::uint32_t* blob,
                    std::uint32_t* index) {
    const std::size_t position = filesNodePosition(text);
    if (position == std::string_view::npos) {
        return false;
    }
    std::size_t cursor = position + 9;
    std::uint32_t values[3] = {0, 0, 0};
    for (int i = 0; i < 3; ++i) {
        while (cursor < text.size() &&
               (text[cursor] == ' ' || text[cursor] == '\r' || text[cursor] == '\n')) {
            ++cursor;
        }
        std::uint64_t value = 0;
        bool any = false;
        while (cursor < text.size() && text[cursor] >= '0' && text[cursor] <= '9') {
            value = value * 10 + static_cast<std::uint64_t>(text[cursor] - '0');
            ++cursor;
            any = true;
        }
        if (!any || value > 0xFFFFFFFFull) {
            return false;
        }
        values[i] = static_cast<std::uint32_t>(value);
        while (cursor < text.size() && text[cursor] == ' ') {
            ++cursor;
        }
        if (i < 2) {
            if (cursor >= text.size() || text[cursor] != ',') {
                return false;
            }
            ++cursor;
        }
    }
    *data = values[0];
    *blob = values[1];
    *index = values[2];
    return true;
}

std::string withFilesNode(std::string_view text, std::uint32_t data, std::uint32_t blob,
                          std::uint32_t index) {
    const std::size_t position = filesNodePosition(text);
    if (position == std::string_view::npos) {
        return std::string(text);
    }
    const std::size_t close = text.find('}', position);
    std::string result(text.substr(0, position));
    result += "{\"Files\"," + std::to_string(data) + "," + std::to_string(blob) + "," +
              std::to_string(index) + "}";
    if (close != std::string_view::npos) {
        result += text.substr(close + 1);
    }
    return result;
}

std::size_t chunkCount(std::size_t length) {
    return (length + kBlobChunkPayload - 1) / kBlobChunkPayload;
}

struct SourceTable {
    std::string descriptor;
    std::uint32_t data = 0;
    std::uint32_t blob = 0;
    std::uint32_t index = 0;
};

} // namespace

bool repackDatabase(const std::filesystem::path& source, const std::filesystem::path& target,
                    bool force, std::u16string* error) {
    (void)force;
    std::u16string localError;
    const std::unique_ptr<Database> database = Database::open(source, &localError);
    if (database == nullptr) {
        setError(error, localError);
        return false;
    }
    const DatabaseInfo& info = database->info();
    if (info.format != DatabaseFormat::Version8_3_8) {
        setError(error, u"Пересборка поддерживается только для баз 8.3.8, а файл версии " +
                            info.versionText);
        return false;
    }
    if (!info.warnings.empty()) {
        setError(error,
                 u"В базе есть таблицы, которые не удалось разобрать: пересборка потеряет их "
                 u"данные: " +
                     info.warnings.front());
        return false;
    }

    const std::uint32_t pageSize = info.pageSize;
    const std::shared_ptr<PageFile> sourceFile = PageFile::open(source, &localError);
    if (!sourceFile) {
        setError(error, localError);
        return false;
    }
    sourceFile->setPageSize(pageSize);

    std::vector<std::uint8_t> databaseHeader(pageSize);
    if (!sourceFile->readPage(0, databaseHeader, &localError)) {
        setError(error, localError);
        return false;
    }

    // The free-page list of 8.3.8 is not carried over: it names page numbers
    // of the source file, and the new file is written without gaps.  Free
    // pages hold no data, so dropping the list loses nothing (ADR-0024).
    // A malformed list must not block the repair, so the object is not even
    // read here; `verify` reports its state separately.

    // Root object: catalog plus one descriptor blob per table.
    auto rootReader =
        ObjectReader::open(sourceFile, DatabaseFormat::Version8_3_8, kRootObjectPage, &localError);
    if (!rootReader) {
        setError(error, localError);
        return false;
    }
    std::vector<std::uint8_t> rootStream;
    if (!rootReader->readAll(rootStream, &localError)) {
        setError(error, localError);
        return false;
    }
    ObjectVersions rootVersions;
    {
        std::vector<std::uint8_t> header(pageSize);
        if (!sourceFile->readPage(kRootObjectPage, header, &localError)) {
            setError(error, localError);
            return false;
        }
        rootVersions = versionsOf(header);
    }

    std::vector<std::uint8_t> catalog;
    if (!readBlobChain(rootStream, 1, catalog, &localError)) {
        setError(error, localError);
        return false;
    }
    if (catalog.size() < 36) {
        setError(error, u"Каталог таблиц в корневом объекте слишком короткий");
        return false;
    }
    const std::int32_t tableCount =
        static_cast<std::int32_t>(ByteReader::u32At(catalog, 32));
    if (tableCount < 0 || tableCount > 1'000'000 ||
        catalog.size() < 36 + static_cast<std::size_t>(tableCount) * 4) {
        setError(error, u"Некорректный каталог таблиц в корневом объекте");
        return false;
    }

    std::vector<SourceTable> tables(static_cast<std::size_t>(tableCount));
    std::set<std::uint32_t> blocks;
    for (std::size_t i = 0; i < tables.size(); ++i) {
        const std::uint32_t chunk = ByteReader::u32At(catalog, 36 + i * 4);
        std::vector<std::uint8_t> descriptor;
        if (!readBlobChain(rootStream, chunk, descriptor, &localError)) {
            setError(error, localError);
            return false;
        }
        SourceTable& table = tables[i];
        table.descriptor.assign(reinterpret_cast<const char*>(descriptor.data()),
                                descriptor.size());
        if (!parseFilesNode(table.descriptor, &table.data, &table.blob, &table.index)) {
            setError(error, u"Не удалось разобрать узел Files в описании таблицы " +
                                ascii(std::to_string(i + 1)));
            return false;
        }
        if (table.data != 0) {
            blocks.insert(table.data);
        }
        if (table.blob != 0) {
            blocks.insert(table.blob);
        }
        if (table.index != 0) {
            blocks.insert(table.index);
        }
    }

    // Plan page numbers: pages 0..2 are fixed, every other object gets a header
    // page followed by its data pages.  The root object is written last, so its
    // stream size (which depends on the descriptors) does not affect the plan.
    std::vector<std::uint32_t> ordered(blocks.begin(), blocks.end());
    std::map<std::uint32_t, std::uint32_t> mapping;
    std::uint32_t nextPage = kInitialPages;
    const std::uint64_t fatCapacity = pageSize / 4 - 6;
    const std::uint64_t entriesPerFatPage = pageSize / 4;
    for (const std::uint32_t block : ordered) {
        auto reader =
            ObjectReader::open(sourceFile, DatabaseFormat::Version8_3_8, block, &localError);
        if (!reader) {
            setError(error, localError);
            return false;
        }
        const std::uint64_t length = reader->length();
        std::uint64_t dataPages = length == 0 ? 0 : (length + pageSize - 1) / pageSize;
        std::uint64_t fatPages = 0;
        if (dataPages > fatCapacity) {
            fatPages = (dataPages + entriesPerFatPage - 1) / entriesPerFatPage;
        }
        mapping[block] = nextPage;
        nextPage += static_cast<std::uint32_t>(1 + dataPages + fatPages);
    }

    // New descriptors reference the planned page numbers.
    for (SourceTable& table : tables) {
        const auto newData = table.data == 0 ? 0 : mapping[table.data];
        const auto newBlob = table.blob == 0 ? 0 : mapping[table.blob];
        const auto newIndex = table.index == 0 ? 0 : mapping[table.index];
        table.descriptor =
            withFilesNode(table.descriptor, newData, newBlob, newIndex);
    }

    // Rebuild the root blob stream: one reserved chunk, the catalog, then the
    // descriptor chains.  Catalog references are chunk indices.
    const std::size_t catalogLength = 32 + 4 + tables.size() * 4;
    const std::size_t catalogChunks = chunkCount(catalogLength);
    std::vector<std::uint32_t> descriptorChunk(tables.size());
    std::uint32_t nextChunk = static_cast<std::uint32_t>(1 + catalogChunks);
    for (std::size_t i = 0; i < tables.size(); ++i) {
        descriptorChunk[i] = nextChunk;
        nextChunk += static_cast<std::uint32_t>(chunkCount(tables[i].descriptor.size()));
    }
    const std::uint32_t totalChunks = nextChunk;
    std::vector<std::uint8_t> newRoot(
        static_cast<std::size_t>(totalChunks) * kBlobChunkSize, std::uint8_t{0});

    std::vector<std::uint8_t> catalogBytes(catalogLength, std::uint8_t{0});
    std::memcpy(catalogBytes.data(), catalog.data(), 32);
    ByteWriter::u32At(catalogBytes, 32, static_cast<std::uint32_t>(tables.size()));
    for (std::size_t i = 0; i < tables.size(); ++i) {
        ByteWriter::u32At(catalogBytes, 36 + i * 4, descriptorChunk[i]);
    }
    writeBlobChain(newRoot, 1, catalogBytes);
    for (std::size_t i = 0; i < tables.size(); ++i) {
        writeBlobChain(
            newRoot, descriptorChunk[i],
            std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(tables[i].descriptor.data()),
                tables[i].descriptor.size()));
    }

    const std::filesystem::path working = target.string() + ".v8tool-new";
    const std::shared_ptr<PageStore> store =
        PageStore::createBlank(target, working, pageSize, kInitialPages, &localError);
    if (!store) {
        setError(error, localError);
        return false;
    }
    ObjectWriter writer(store);

    // Objects in ascending order of their old page numbers; the header page is
    // always the current end of the file, which matches the planned number.
    for (const std::uint32_t block : ordered) {
        auto reader =
            ObjectReader::open(sourceFile, DatabaseFormat::Version8_3_8, block, &localError);
        if (!reader) {
            store->discard();
            setError(error, localError);
            return false;
        }
        std::vector<std::uint8_t> stream;
        if (!reader->readAll(stream, &localError)) {
            store->discard();
            setError(error, localError);
            return false;
        }
        std::vector<std::uint8_t> header(pageSize);
        if (!sourceFile->readPage(block, header, &localError)) {
            store->discard();
            setError(error, localError);
            return false;
        }
        const ObjectVersions versions = versionsOf(header);
        std::uint32_t headerPage = 0;
        if (!store->appendPages(1, &headerPage, &localError)) {
            store->discard();
            setError(error, localError);
            return false;
        }
        if (headerPage != mapping[block]) {
            store->discard();
            setError(error, u"Внутренняя ошибка планирования страниц при пересборке");
            return false;
        }
        if (!writer.writeAll(headerPage, stream, versions, &localError)) {
            store->discard();
            setError(error, localError);
            return false;
        }
    }

    if (!writer.writeAll(kRootObjectPage, newRoot, rootVersions, &localError)) {
        store->discard();
        setError(error, localError);
        return false;
    }

    std::vector<std::uint8_t> freeObject(pageSize, std::uint8_t{0});
    freeObject[0] = kFreeSignature0;
    freeObject[1] = kFreeSignature1;
    // A freshly written file has no free pages: count and version stay zero.
    if (!store->writePage(kFreeObjectPage, freeObject, &localError)) {
        store->discard();
        setError(error, localError);
        return false;
    }

    std::vector<std::uint8_t> newHeader(pageSize, std::uint8_t{0});
    std::memcpy(newHeader.data(), databaseHeader.data(), kDatabaseHeaderSize);
    ByteWriter::u32At(newHeader, 12, static_cast<std::uint32_t>(store->pageCount()));
    ByteWriter::u32At(newHeader, 16, 1);
    ByteWriter::u32At(newHeader, 20, pageSize);
    if (!store->writePage(0, newHeader, &localError)) {
        store->discard();
        setError(error, localError);
        return false;
    }
    if (!store->commit(false, &localError)) {
        store->discard();
        setError(error, localError);
        return false;
    }
    return true;
}

bool verifyDatabase(const std::filesystem::path& path, bool checkIndexes,
                    std::vector<std::u16string>& problems, std::u16string* error) {
    problems.clear();
    std::u16string localError;
    const std::unique_ptr<Database> database = Database::open(path, &localError);
    if (database == nullptr) {
        setError(error, localError);
        return false;
    }
    const DatabaseInfo& info = database->info();
    if (info.format == DatabaseFormat::Unknown) {
        problems.push_back(u"Неизвестная раскладка базы");
    }
    for (const std::u16string& warning : info.warnings) {
        problems.push_back(warning);
    }

    const std::shared_ptr<PageFile> file = PageFile::open(path, &localError);
    if (!file) {
        setError(error, localError);
        return false;
    }
    file->setPageSize(info.pageSize);
    if (file->byteSize() != static_cast<std::uint64_t>(info.pageCount) * info.pageSize) {
        problems.push_back(u"Размер файла не соответствует числу страниц в заголовке");
    }

    std::set<std::uint32_t> freePages;
    if (info.format == DatabaseFormat::Version8_3_8) {
        FreePageList freeList;
        if (!readFreePageList(file, freeList, &localError)) {
            problems.push_back(u"Список свободных страниц не читается: " + localError);
        } else {
            freePages.insert(freeList.pages.begin(), freeList.pages.end());
            // A free page must not belong to any object: the platform treats
            // such a pair as corruption and may overwrite live data.
            for (const auto& table : database->tables()) {
                const TableFiles files = table->files();
                for (const std::uint32_t block : {files.data, files.blob, files.index}) {
                    if (block == 0) {
                        continue;
                    }
                    if (freePages.count(block) != 0) {
                        problems.push_back(u"Таблица " + table->name() + u": страница " +
                                           ascii(std::to_string(block)) +
                                           u" одновременно в списке свободных");
                    }
                    auto reader = ObjectReader::open(file, info.format, block, &localError);
                    if (!reader) {
                        continue; // reported by the table checks below
                    }
                    for (const std::uint32_t page : reader->dataPages()) {
                        if (freePages.count(page) != 0) {
                            problems.push_back(u"Таблица " + table->name() + u": страница " +
                                               ascii(std::to_string(page)) +
                                               u" одновременно в списке свободных");
                        }
                    }
                }
            }
        }
    }

    for (const auto& table : database->tables()) {
        const std::u16string name = u"Таблица " + table->name();
        const TableFiles files = table->files();
        if (files.data == 0) {
            problems.push_back(name + u": нет файла данных");
        }
        if (files.blob != 0) {
            auto blob = ObjectReader::open(file, info.format, files.blob, &localError);
            if (!blob) {
                problems.push_back(name + u": файл BLOB не читается: " + localError);
            } else if (blob->length() % 256 != 0) {
                problems.push_back(name + u": длина файла BLOB не кратна 256 байтам");
            }
        }
        if (checkIndexes && files.index != 0) {
            std::vector<std::vector<IndexEntry>> entries;
            std::vector<IndexStats> stats;
            if (!readTableIndexes(*database, *table, entries, &stats, &localError)) {
                problems.push_back(name + u": индексы не читаются: " + localError);
                continue;
            }
            std::uint32_t live = 0;
            std::vector<std::uint8_t> raw;
            for (std::uint32_t record = 0; record < table->recordCount(); ++record) {
                if (!table->readRecordRaw(record, raw, &localError)) {
                    problems.push_back(name + u": запись " + ascii(std::to_string(record)) +
                                       u" не читается: " + localError);
                    continue;
                }
                if (raw.empty() || raw[0] != 0) {
                    continue;
                }
                ++live;
            }
            for (std::size_t i = 0; i < table->indexes().size(); ++i) {
                const IndexInfo& indexInfo = table->indexes()[i];
                const std::u16string indexName = name + u": индекс " + indexInfo.name;
                if (entries[i].size() != live) {
                    problems.push_back(indexName + u": ключей " +
                                       ascii(std::to_string(entries[i].size())) +
                                       u", а живых записей " + ascii(std::to_string(live)));
                }
                std::vector<std::uint8_t> previous;
                for (std::size_t k = 0; k < entries[i].size(); ++k) {
                    const IndexEntry& entry = entries[i][k];
                    if (entry.key.size() != stats[i].keyLength) {
                        problems.push_back(indexName + u": ключ неверной длины");
                        break;
                    }
                    if (!previous.empty() && entry.key < previous) {
                        problems.push_back(indexName + u": ключи идут не по порядку");
                        break;
                    }
                    if (indexInfo.unique && !previous.empty() && entry.key == previous) {
                        problems.push_back(indexName + u": повтор ключа в уникальном индексе");
                        break;
                    }
                    previous = entry.key;
                    if (!table->readRecordRaw(entry.record, raw, &localError)) {
                        problems.push_back(indexName + u": ключ ссылается на запись " +
                                           ascii(std::to_string(entry.record)) + u", её нет");
                        break;
                    }
                    std::vector<std::uint8_t> computed;
                    if (!computeIndexKey(*table, indexInfo.fields, raw, stats[i].keyLength,
                                         computed, &localError)) {
                        problems.push_back(indexName + u": ключ записи " +
                                           ascii(std::to_string(entry.record)) + u" не строится: " +
                                           localError);
                        break;
                    }
                    if (computed != entry.key) {
                        problems.push_back(indexName + u": ключ записи " +
                                           ascii(std::to_string(entry.record)) +
                                           u" не совпадает с данными");
                        break;
                    }
                }
            }
        }
    }
    return true;
}

} // namespace v8::storage
