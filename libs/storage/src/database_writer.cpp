#include "v8/storage/database_writer.h"

#include <algorithm>
#include <set>
#include <array>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include "blob_chain.h"
#include "descriptor_text.h"
#include "free_page_space.h"
#include "index_builder.h"
#include "index_key.h"
#include "object_reader.h"
#include "object_writer.h"
#include "page_store.h"
#include "v8/base/string_utils.h"
#include "v8/storage/bytes.h"
#include "v8/storage/index.h"

namespace v8::storage {
namespace {

using internal::chunkCount;using internal::kBlobChunkPayload;
using internal::kBlobChunkSize;
using internal::readBlobChain;
using internal::withFilesNode;
using internal::writeBlobChain;

/// Файл данных файловой базы: запись идёт в `1Cv8.1CD`, а команды принимают и
/// папку базы, и сам файл — как чтение.  Без этого папка попадала в
/// `checkTargetWritable`, Windows отказывал в эксклюзивном открытии каталога, и
/// пользователь видел «файл базы открыт другой программой».
std::filesystem::path resolveDataFile(const std::filesystem::path& path,
                                      std::u16string* error) {
    std::error_code ignored;
    if (!std::filesystem::is_directory(path, ignored) || ignored) {
        return path;
    }
    std::filesystem::path dataFile;
    for (const std::filesystem::directory_entry& entry :
         std::filesystem::directory_iterator(path, ignored)) {
        if (ignored) {
            break;
        }
        std::error_code fileError;
        if (!entry.is_regular_file(fileError) || fileError) {
            continue;
        }
        if (v8::base::equalsIgnoreCase(entry.path().filename().u16string(), u"1Cv8.1CD")) {
            dataFile = entry.path();
            break;
        }
    }
    if (dataFile.empty() && error != nullptr) {
        *error = u"В папке «" + path.u16string() +
                 u"» нет файла 1Cv8.1CD — это не папка файловой базы 1С";
    }
    return dataFile;
}

/// Root object of the 8.3.8 database and the chunk of its first blob, which
/// holds the table catalog (1cd-format.md §5).
constexpr std::uint32_t kRootObjectBlock = 2;
constexpr std::uint32_t kRootCatalogChunk = 1;
/// Locale of the root object and the `u32` table counter after it.
constexpr std::size_t kRootLocaleSize = 32;
constexpr std::size_t kRootCatalogHeader = kRootLocaleSize + 4;

std::u16string ascii(std::string_view text) {    return std::u16string(text.begin(), text.end());
}

void setError(std::u16string* error, std::u16string text) {
    if (error != nullptr) {
        *error = std::move(text);
    }
}

std::u16string tablePrefix(std::u16string_view table) {
    return u"Таблица " + std::u16string(table) + u": ";
}

std::u16string recordPrefix(std::u16string_view table, std::uint32_t record) {
    return tablePrefix(table) + u"запись " + ascii(std::to_string(record)) + u": ";
}

bool readObjectRange(const std::shared_ptr<PageStore>& store, std::uint32_t block,
                     std::uint64_t offset, std::span<std::uint8_t> out,
                     std::u16string* error) {
    auto reader = ObjectReader::open(store, DatabaseFormat::Version8_3_8, block, error);
    if (!reader) {
        return false;
    }
    return reader->readAt(offset, out, error);
}

bool isBlobField(FieldType type) {
    return type == FieldType::Memo || type == FieldType::Text || type == FieldType::Image;
}

} // namespace

struct DatabaseEditor::Impl {
    std::filesystem::path path;
    std::filesystem::path workingPath;
    WriteOptions options;
    std::shared_ptr<PageStore> store;
    std::unique_ptr<ObjectWriter> writer;
    std::unique_ptr<FreePageSpace> freePages;
    std::unique_ptr<Database> view;
    bool dirty = false;
    /// Tables whose blob file must be compacted before the change is saved.
    std::set<std::u16string> blobDirty;

    bool reload(std::u16string* error) {
        // The editor re-reads its own working copy through a fresh `Database`,
        // so the stream buffers must reach the file first: otherwise the reader
        // sees page zero as it was before the last growth.  Measured on
        // libstdc++ 13 (ubuntu-latest, GCC 13): the file is 15 pages while the
        // header still names 14, and appending rows fails with «Размер файла
        // базы не соответствует числу страниц в заголовке».
        if (!store->flushBuffers(error)) {
            return false;
        }
        view = Database::open(workingPath, error);
        return view != nullptr;
    }
};

namespace {

/// Loads every index of the table from the working copy, keeping the raw key
/// bytes: entries of unchanged rows never have to be re-encoded.
bool loadIndexes(DatabaseEditor::Impl& impl, const Table& table,
                 std::vector<std::vector<IndexEntry>>& entries,
                 std::vector<std::uint32_t>& lengths, std::u16string* error) {
    entries.assign(table.indexes().size(), {});
    lengths.assign(table.indexes().size(), 0);
    for (std::size_t i = 0; i < table.indexes().size(); ++i) {
        IndexStats stats;
        if (!readIndexEntries(*impl.view, table, i, entries[i], &stats, error)) {
            return false;
        }
        lengths[i] = stats.keyLength;
    }
    return true;
}

/// Sorts the entries, rejects duplicate keys in unique indexes and rewrites the
/// whole index object with fresh trees.
bool storeIndexes(DatabaseEditor::Impl& impl, const Table& table,
                  std::vector<std::vector<IndexEntry>> entries,
                  const std::vector<std::uint32_t>& lengths, std::u16string* error) {
    if (table.indexes().empty()) {
        return true;
    }
    if (table.files().index == 0) {
        setError(error, tablePrefix(table.name()) + u"нет файла индексов");
        return false;
    }
    std::vector<IndexBuildData> data(table.indexes().size());
    for (std::size_t i = 0; i < table.indexes().size(); ++i) {
        std::stable_sort(entries[i].begin(), entries[i].end(),
                         [](const IndexEntry& a, const IndexEntry& b) {
                             if (a.key != b.key) {
                                 return a.key < b.key;
                             }
                             return a.record < b.record;
                         });
        if (table.indexes()[i].unique) {
            for (std::size_t k = 1; k < entries[i].size(); ++k) {
                if (entries[i][k - 1].key == entries[i][k].key) {
                    setError(error, tablePrefix(table.name()) + u"индекс " +
                                        table.indexes()[i].name +
                                        u" уникальный, такое значение уже есть в таблице");
                    return false;
                }
            }
        }
        data[i].keyLength = lengths[i];
        data[i].unique = table.indexes()[i].unique;
        data[i].entries = std::move(entries[i]);
    }
    std::vector<std::uint8_t> stream;
    if (!buildIndexObjectStream(data, impl.view->info().pageSize, stream, error)) {
        return false;
    }
    return impl.writer->writeAll(table.files().index, stream, error);
}

std::uint32_t readU32(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return ByteReader::u32At(bytes, offset);
}

std::uint16_t readU16(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return ByteReader::u16At(bytes, offset);
}

/// Rewrites the blob file of a table from the values referenced by its live
/// rows.  Deleting or replacing a row leaves unreferenced blob chunks behind;
/// this compaction removes them and renumbers the chunks consistently.
bool compactTableBlobs(DatabaseEditor::Impl& impl, const Table& table, std::u16string* error) {
    if (table.files().data == 0 || table.files().blob == 0) {
        return true;
    }
    std::vector<std::uint8_t> data;
    if (!impl.writer->readAll(table.files().data, data, error)) {
        return false;
    }
    std::vector<std::uint8_t> blob;
    if (!impl.writer->readAll(table.files().blob, blob, error)) {
        return false;
    }
    const std::uint32_t recordLength = table.recordLength();
    if (recordLength == 0 || data.size() % recordLength != 0) {
        setError(error, tablePrefix(table.name()) +
                            u"длина файла данных не кратна длине записи");
        return false;
    }
    const std::size_t recordCount = data.size() / recordLength;
    std::vector<std::uint8_t> fresh(kBlobChunkSize, std::uint8_t{0});
    bool sawBlobField = false;

    const auto readValue = [&](std::uint32_t chunk, std::uint32_t length,
                               std::vector<std::uint8_t>& out) {
        out.clear();
        std::uint32_t current = chunk;
        while (current != 0 && out.size() < length) {
            const std::size_t offset = static_cast<std::size_t>(current) * kBlobChunkSize;
            if (offset + kBlobChunkSize > blob.size()) {
                return false;
            }
            const std::uint16_t used = readU16(blob, offset + 4);
            if (used > kBlobChunkPayload) {
                return false;
            }
            const std::size_t take = std::min<std::size_t>(used, length - out.size());
            out.insert(out.end(), blob.begin() + static_cast<std::ptrdiff_t>(offset + 6),
                       blob.begin() + static_cast<std::ptrdiff_t>(offset + 6 + take));
            current = readU32(blob, offset);
        }
        return out.size() == length;
    };

    for (std::size_t rowIndex = 0; rowIndex < recordCount; ++rowIndex) {
        std::span<std::uint8_t> row(data.data() + rowIndex * recordLength, recordLength);
        const bool deleted = row[0] != 0;
        for (const Field& field : table.fields()) {
            if (field.type != FieldType::Memo && field.type != FieldType::Text &&
                field.type != FieldType::Image) {
                continue;
            }
            sawBlobField = true;
            const std::size_t refOffset = field.offset + (field.nullable ? 1u : 0u);
            if (refOffset + 8 > row.size()) {
                continue;
            }
            if (deleted) {
                // The record is unused; its references would dangle after the
                // renumbering, so they are cleared.
                if (refOffset >= 5) {
                    std::fill(row.begin() + static_cast<std::ptrdiff_t>(refOffset),
                              row.begin() + static_cast<std::ptrdiff_t>(refOffset + 8),
                              std::uint8_t{0});
                    if (field.nullable) {
                        row[field.offset] = 0;
                    }
                }
                continue;
            }
            if (field.nullable && row[field.offset] == 0) {
                continue;
            }
            const std::uint32_t chunk = readU32(row, refOffset);
            const std::uint32_t length = readU32(row, refOffset + 4);
            if (chunk == 0 || length == 0) {
                ByteWriter::u32At(row, refOffset, 0);
                ByteWriter::u32At(row, refOffset + 4, 0);
                continue;
            }
            std::vector<std::uint8_t> value;
            if (!readValue(chunk, length, value)) {
                setError(error, tablePrefix(table.name()) + u"значение BLOB поля " + field.name +
                                    u" записи " + ascii(std::to_string(rowIndex)) +
                                    u" не читается");
                return false;
            }
            const std::uint32_t newChunk =
                static_cast<std::uint32_t>(fresh.size() / kBlobChunkSize);
            std::size_t offset = 0;
            std::uint32_t index = newChunk;
            while (offset < value.size()) {
                const std::size_t used = std::min(kBlobChunkPayload, value.size() - offset);
                const bool last = offset + used >= value.size();
                std::array<std::uint8_t, kBlobChunkSize> piece{};
                ByteWriter::u32At(piece, 0, last ? 0 : index + 1);
                ByteWriter::u16At(piece, 4, static_cast<std::uint16_t>(used));
                std::memcpy(piece.data() + 6, value.data() + offset, used);
                fresh.insert(fresh.end(), piece.begin(), piece.end());
                offset += used;
                ++index;
            }
            ByteWriter::u32At(row, refOffset, newChunk);
            ByteWriter::u32At(row, refOffset + 4, static_cast<std::uint32_t>(value.size()));
        }
    }

    if (!sawBlobField) {
        return true;
    }
    if (!impl.writer->writeAll(table.files().data, data, error)) {
        return false;
    }
    return impl.writer->writeAll(table.files().blob, fresh, error);
}

/// Reads the table catalog of the root object: the locale, and one descriptor
/// per table in catalog order (1cd-format.md §5).
bool readRootDescriptors(DatabaseEditor::Impl& impl,
                         std::vector<std::vector<std::uint8_t>>* descriptors,
                         std::array<std::uint8_t, kRootLocaleSize>* locale,
                         std::u16string* error) {
    auto reader = ObjectReader::open(impl.store, DatabaseFormat::Version8_3_8, kRootObjectBlock,
                                     error);
    if (!reader) {
        return false;
    }
    std::vector<std::uint8_t> rootStream;
    if (!reader->readAll(rootStream, error)) {
        return false;
    }
    std::vector<std::uint8_t> catalog;
    if (!readBlobChain(rootStream, kRootCatalogChunk, catalog, error)) {
        return false;
    }
    if (catalog.size() < kRootCatalogHeader) {
        setError(error, u"Каталог таблиц в корневом объекте слишком короткий");
        return false;
    }
    const std::int32_t tableCount =
        static_cast<std::int32_t>(ByteReader::u32At(catalog, kRootLocaleSize));
    if (tableCount < 0 || tableCount > 1'000'000 ||
        catalog.size() < kRootCatalogHeader + static_cast<std::size_t>(tableCount) * 4) {
        setError(error, u"Некорректный каталог таблиц в корневом объекте");
        return false;
    }
    descriptors->clear();
    descriptors->reserve(static_cast<std::size_t>(tableCount));
    for (std::int32_t i = 0; i < tableCount; ++i) {
        const std::uint32_t chunk =
            ByteReader::u32At(catalog, kRootCatalogHeader + static_cast<std::size_t>(i) * 4);
        std::vector<std::uint8_t> bytes;
        if (!readBlobChain(rootStream, chunk, bytes, error)) {
            return false;
        }
        descriptors->push_back(std::move(bytes));
    }
    if (locale != nullptr) {
        std::copy(catalog.begin(), catalog.begin() + kRootLocaleSize, locale->begin());
    }
    return true;
}

/// Rewrites the whole table catalog and the descriptor chains of the root
/// object.  The layout is the one the platform writes: chunk 0 is reserved,
/// chunk 1 starts the catalog, then one chain per descriptor.
bool writeRootDescriptors(DatabaseEditor::Impl& impl,
                          const std::vector<std::vector<std::uint8_t>>& descriptors,
                          const std::array<std::uint8_t, kRootLocaleSize>& locale,
                          std::u16string* error) {
    const std::size_t catalogLength = kRootCatalogHeader + descriptors.size() * 4;
    const std::size_t catalogChunks = chunkCount(catalogLength);
    std::vector<std::uint32_t> firstChunk(descriptors.size());
    std::uint32_t nextChunk = kRootCatalogChunk + static_cast<std::uint32_t>(catalogChunks);
    for (std::size_t i = 0; i < descriptors.size(); ++i) {
        firstChunk[i] = nextChunk;
        nextChunk += static_cast<std::uint32_t>(chunkCount(descriptors[i].size()));
    }
    std::vector<std::uint8_t> rebuilt(static_cast<std::size_t>(nextChunk) * kBlobChunkSize,
                                      std::uint8_t{0});
    std::vector<std::uint8_t> catalogBytes(catalogLength, std::uint8_t{0});
    std::copy(locale.begin(), locale.end(), catalogBytes.begin());
    ByteWriter::u32At(catalogBytes, kRootLocaleSize,
                      static_cast<std::uint32_t>(descriptors.size()));
    for (std::size_t i = 0; i < descriptors.size(); ++i) {
        ByteWriter::u32At(catalogBytes, kRootCatalogHeader + i * 4, firstChunk[i]);
    }
    writeBlobChain(rebuilt, kRootCatalogChunk, catalogBytes);
    for (std::size_t i = 0; i < descriptors.size(); ++i) {
        writeBlobChain(rebuilt, firstChunk[i], descriptors[i]);
    }
    return impl.writer->writeAll(kRootObjectBlock, rebuilt, error);
}

/// Appends one descriptor to the table catalog of the root object.
bool appendTableDescriptor(DatabaseEditor::Impl& impl, std::u16string_view descriptor,
                           std::u16string* error) {
    std::vector<std::vector<std::uint8_t>> descriptors;
    std::array<std::uint8_t, kRootLocaleSize> locale{};
    if (!readRootDescriptors(impl, &descriptors, &locale, error)) {
        return false;
    }
    const std::string added = v8::base::toUtf8(descriptor);
    descriptors.emplace_back(added.begin(), added.end());
    return writeRootDescriptors(impl, descriptors, locale, error);
}

/// Replaces the descriptor of the table `tableName` in the root catalog; the
/// other descriptors are kept byte for byte.
bool replaceTableDescriptor(DatabaseEditor::Impl& impl, std::u16string_view tableName,
                            std::u16string_view descriptor, std::u16string* error) {
    std::vector<std::vector<std::uint8_t>> descriptors;
    std::array<std::uint8_t, kRootLocaleSize> locale{};
    if (!readRootDescriptors(impl, &descriptors, &locale, error)) {
        return false;
    }
    const std::string prefix = v8::base::toUtf8(u"{\"" + std::u16string(tableName) + u"\"");
    const std::string added = v8::base::toUtf8(descriptor);
    bool replaced = false;
    for (std::vector<std::uint8_t>& item : descriptors) {
        if (item.size() >= prefix.size() &&
            std::memcmp(item.data(), prefix.data(), prefix.size()) == 0) {
            item.assign(added.begin(), added.end());
            replaced = true;
            break;
        }
    }
    if (!replaced) {
        setError(error, u"В каталоге таблиц нет описания " + std::u16string(tableName));
        return false;
    }
    return writeRootDescriptors(impl, descriptors, locale, error);
}

/// Inserts new field nodes into the table descriptor before the `Indexes` node.
/// Descriptors use plain LF line ends and a `},` separator between fields.
std::u16string withAddedFields(std::u16string_view descriptor,
                               const std::vector<std::u16string>& fieldLines) {
    const std::u16string marker = u"\n},\n{\"Indexes\"";
    const std::size_t pos = descriptor.find(marker);
    if (pos == std::u16string_view::npos) {
        return std::u16string(descriptor);
    }
    std::u16string inserted;
    for (const std::u16string& line : fieldLines) {
        inserted += u",\n" + line;
    }
    std::u16string result(descriptor);
    result.insert(pos, inserted);
    return result;
}

} // namespace

DatabaseEditor::DatabaseEditor(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

DatabaseEditor::~DatabaseEditor() = default;

std::unique_ptr<DatabaseEditor> DatabaseEditor::open(const std::filesystem::path& requested,
                                                     const WriteOptions& options,
                                                     std::u16string* error) {
    std::u16string resolveError;
    const std::filesystem::path path =
        resolveDataFile(requested, options.dryRun ? nullptr : &resolveError);
    if (path.empty()) {
        setError(error, resolveError);
        return nullptr;
    }
    std::u16string readError;
    const std::unique_ptr<Database> probe = Database::open(path, &readError);
    if (!probe) {
        // Чтение отказало не всегда из-за формата: файл мог быть занят чужой
        // программой.  У занятого файла совет полезнее, чем «не удалось открыть».
        std::u16string busyError;
        if (!options.dryRun && !checkTargetWritable(path, &busyError)) {
            setError(error, busyError);
        } else {
            setError(error, readError);
        }
        return nullptr;
    }
    const DatabaseInfo& info = probe->info();
    if (info.format != DatabaseFormat::Version8_3_8) {
        setError(error, u"Запись поддерживается только для баз 8.3.8, а файл версии " +
                            info.versionText);
        return nullptr;
    }

    auto impl = std::make_unique<Impl>();
    impl->path = path;
    impl->options = options;
    impl->workingPath = options.workingPath.empty()
                            ? std::filesystem::path(path.string() + ".v8tool-new")
                            : options.workingPath;
    impl->store = PageStore::open(path, impl->workingPath, error);
    if (!impl->store) {
        return nullptr;
    }
    impl->store->setPageSize(info.pageSize);
    if (!impl->store->refreshPageCount(error)) {
        return nullptr;
    }
    // A file whose free-page bookkeeping we cannot read must not be rewritten:
    // the pages we would hand out or drop may be referenced by someone else.
    impl->freePages = FreePageSpace::load(impl->store, error);
    if (!impl->freePages) {
        return nullptr;
    }
    impl->writer = std::make_unique<ObjectWriter>(impl->store, impl->freePages.get());
    impl->view = Database::open(impl->workingPath, error);
    if (!impl->view) {
        return nullptr;
    }
    return std::unique_ptr<DatabaseEditor>(new DatabaseEditor(std::move(impl)));
}

const Database& DatabaseEditor::database() const {
    return *impl_->view;
}

const Table* DatabaseEditor::findTable(std::u16string_view name) const {
    return impl_->view ? impl_->view->findTable(name) : nullptr;
}

const std::filesystem::path& DatabaseEditor::path() const {
    return impl_->path;
}

bool DatabaseEditor::setField(std::u16string_view tableName, std::uint32_t record,
                              std::u16string_view fieldName, std::u16string_view text,
                              std::u16string* error) {
    const Table* table = findTable(tableName);
    if (table == nullptr) {
        setError(error, u"Таблица не найдена: " + std::u16string(tableName));
        return false;
    }
    const Field* field = table->findField(fieldName);
    if (field == nullptr) {
        setError(error, tablePrefix(table->name()) + u"поле не найдено: " +
                            std::u16string(fieldName));
        return false;
    }
    if (isBlobField(field->type)) {
        setError(error, tablePrefix(table->name()) + u"поле " + field->name +
                            u" хранится в BLOB: используйте putblob");
        return false;
    }
    const bool indexed = !table->indexes().empty() && table->isFieldIndexed(field->name);
    std::vector<std::vector<IndexEntry>> indexEntries;
    std::vector<std::uint32_t> indexLengths;
    if (indexed && !loadIndexes(*impl_, *table, indexEntries, indexLengths, error)) {
        return false;
    }
    if (record >= table->recordCount()) {
        setError(error, recordPrefix(table->name(), record) +
                            u"в таблице " + ascii(std::to_string(table->recordCount())) +
                            u" записей");
        return false;
    }
    if (table->files().data == 0) {
        setError(error, tablePrefix(table->name()) + u"нет файла данных");
        return false;
    }

    const std::uint32_t recordLength = table->recordLength();
    std::vector<std::uint8_t> raw(recordLength);
    if (!readObjectRange(impl_->store, table->files().data,
                         static_cast<std::uint64_t>(record) * recordLength, raw, error)) {
        return false;
    }
    if (raw[0] != 0) {
        setError(error, recordPrefix(table->name(), record) + u"запись помечена как удалённая");
        return false;
    }
    if (!table->encodeFieldText(*field, text, raw, error)) {
        return false;
    }
    if (!impl_->writer->writeRange(table->files().data,
                                   static_cast<std::uint64_t>(record) * recordLength, raw,
                                   error)) {
        return false;
    }
    if (indexed) {
        for (std::size_t i = 0; i < table->indexes().size(); ++i) {
            const IndexInfo& info = table->indexes()[i];
            std::vector<IndexEntry>& list = indexEntries[i];
            list.erase(std::remove_if(list.begin(), list.end(),
                                      [record](const IndexEntry& entry) {
                                          return entry.record == record;
                                      }),
                       list.end());
            IndexEntry updated;
            updated.record = record;
            if (!computeIndexKey(*table, info.fields, raw, indexLengths[i], updated.key, error)) {
                return false;
            }
            list.push_back(std::move(updated));
        }
        if (!storeIndexes(*impl_, *table, std::move(indexEntries), indexLengths, error)) {
            return false;
        }
    }
    impl_->dirty = true;
    return impl_->reload(error);
}

bool DatabaseEditor::setBlob(std::u16string_view tableName, std::uint32_t record,
                             std::u16string_view fieldName,
                             std::span<const std::uint8_t> bytes, std::u16string* error) {
    const Table* table = findTable(tableName);
    if (table == nullptr) {
        setError(error, u"Таблица не найдена: " + std::u16string(tableName));
        return false;
    }
    const Field* field = table->findField(fieldName);
    if (field == nullptr) {
        setError(error, tablePrefix(table->name()) + u"поле не найдено: " +
                            std::u16string(fieldName));
        return false;
    }
    if (!isBlobField(field->type)) {
        setError(error, tablePrefix(table->name()) + u"поле " + field->name +
                            u" не является BLOB-полем");
        return false;
    }
    if (record >= table->recordCount()) {
        setError(error, recordPrefix(table->name(), record) +
                            u"в таблице " + ascii(std::to_string(table->recordCount())) +
                            u" записей");
        return false;
    }
    if (table->files().data == 0) {
        setError(error, tablePrefix(table->name()) + u"нет файла данных");
        return false;
    }
    if (table->files().blob == 0) {
        setError(error, tablePrefix(table->name()) + u"нет файла BLOB-значений");
        return false;
    }

    std::vector<std::uint8_t> blobStream;
    if (!impl_->writer->readAll(table->files().blob, blobStream, error)) {
        return false;
    }
    if (blobStream.size() % kBlobChunkSize != 0) {
        setError(error, tablePrefix(table->name()) + u"длина файла BLOB не кратна 256 байтам");
        return false;
    }

    std::uint32_t existingChunks =
        static_cast<std::uint32_t>(blobStream.size() / kBlobChunkSize);
    // Chunk 0 is the end-of-chain marker, so data chunks start at 1; an empty
    // blob file gets a reserved zero chunk first.
    if (existingChunks == 0) {
        blobStream.assign(kBlobChunkSize, std::uint8_t{0});
        existingChunks = 1;
    }
    std::uint32_t firstChunk = 0;
    if (!bytes.empty()) {
        firstChunk = existingChunks;
        std::size_t offset = 0;
        std::uint32_t chunkIndex = existingChunks;
        while (offset < bytes.size()) {
            const std::size_t count = std::min(kBlobChunkPayload, bytes.size() - offset);
            const bool last = offset + count >= bytes.size();
            std::array<std::uint8_t, kBlobChunkSize> chunk{};
            ByteWriter::u32At(chunk, 0, last ? 0 : chunkIndex + 1);
            ByteWriter::u16At(chunk, 4, static_cast<std::uint16_t>(count));
            std::memcpy(chunk.data() + 6, bytes.data() + offset, count);
            blobStream.insert(blobStream.end(), chunk.begin(), chunk.end());
            offset += count;
            ++chunkIndex;
        }
        if (!impl_->writer->writeAll(table->files().blob, blobStream, error)) {
            return false;
        }
    }

    const std::uint32_t recordLength = table->recordLength();
    const std::uint64_t recordOffset = static_cast<std::uint64_t>(record) * recordLength;
    std::vector<std::uint8_t> raw(recordLength);
    if (!readObjectRange(impl_->store, table->files().data, recordOffset, raw, error)) {
        return false;
    }
    if (raw[0] != 0) {
        setError(error, recordPrefix(table->name(), record) + u"запись помечена как удалённая");
        return false;
    }
    const std::size_t payloadOffset =
        field->offset + (field->nullable ? 1 : 0);
    if (payloadOffset + 8 > raw.size()) {
        setError(error, tablePrefix(table->name()) + u"поле " + field->name +
                            u" не помещается в запись");
        return false;
    }
    if (field->nullable) {
        raw[field->offset] = bytes.empty() ? 0 : 1;
    }
    ByteWriter::u32At(raw, payloadOffset, bytes.empty() ? 0 : firstChunk);
    ByteWriter::u32At(raw, payloadOffset + 4, static_cast<std::uint32_t>(bytes.size()));
    if (!impl_->writer->writeRange(table->files().data, recordOffset, raw, error)) {
        return false;
    }
    if (table->files().blob != 0) {
        impl_->blobDirty.insert(table->name());
    }
    impl_->dirty = true;
    return impl_->reload(error);
}

bool DatabaseEditor::appendRecord(std::u16string_view tableName, const FieldValues& values,
                                  std::uint32_t* newRecord, std::u16string* error) {
    const Table* table = findTable(tableName);
    if (table == nullptr) {
        setError(error, u"Таблица не найдена: " + std::u16string(tableName));
        return false;
    }
    if (table->files().data == 0) {
        setError(error, tablePrefix(table->name()) +
                            u"нет файла данных: таблица пуста, создать её объект данных "
                            u"на этом этапе нельзя");
        return false;
    }

    std::vector<std::vector<IndexEntry>> indexEntries;
    std::vector<std::uint32_t> indexLengths;
    if (!table->indexes().empty() &&
        !loadIndexes(*impl_, *table, indexEntries, indexLengths, error)) {
        return false;
    }

    std::vector<std::uint8_t> record;
    if (!table->encodeRecordText(values, record, error)) {
        return false;
    }
    std::vector<std::uint8_t> dataStream;
    if (!impl_->writer->readAll(table->files().data, dataStream, error)) {
        return false;
    }
    if (record.empty() || dataStream.size() % record.size() != 0) {
        setError(error, tablePrefix(table->name()) +
                            u"длина файла данных не кратна длине записи");
        return false;
    }
    std::uint32_t count = static_cast<std::uint32_t>(dataStream.size() / record.size());
    if (count == 0) {
        // A data file always starts with record 0, the head of the free-record
        // chain; its first byte marks it as free.
        std::vector<std::uint8_t> service(record.size(), std::uint8_t{0});
        service[0] = 1;
        dataStream.insert(dataStream.end(), service.begin(), service.end());
        count = 1;
    }

    // deleteRecord() pushes a freed row onto the chain: record 0 keeps the
    // head, the head keeps the next one.  Occupying a freed slot instead of
    // appending keeps the data file from growing when rows are deleted and
    // added again, so the chain is followed here (open question 12 of the
    // format notes).  It is trusted only when record 0 is the service record:
    // in a database without one the bytes after the flag belong to row data.
    std::uint32_t insertAt = count;
    if (record.size() >= 5 && dataStream[0] != 0) {
        const std::uint32_t head = ByteReader::u32At(dataStream, 1);
        if (head != 0) {
            if (head >= count) {
                setError(error, tablePrefix(table->name()) +
                                    u"цепочка свободных записей указывает на запись " +
                                    ascii(std::to_string(head)) + u" за пределами данных");
                return false;
            }
            const std::size_t offset = static_cast<std::size_t>(head) * record.size();
            if (dataStream[offset] == 0) {
                setError(error, recordPrefix(table->name(), head) +
                                    u"цепочка свободных записей указывает на живую запись");
                return false;
            }
            ByteWriter::u32At(dataStream, 1, ByteReader::u32At(dataStream, offset + 1));
            std::copy(record.begin(), record.end(),
                      dataStream.begin() + static_cast<std::ptrdiff_t>(offset));
            insertAt = head;
        }
    }
    if (insertAt == count) {
        dataStream.insert(dataStream.end(), record.begin(), record.end());
        if (!impl_->writer->writeAll(table->files().data, dataStream, error)) {
            return false;
        }
    } else {
        // Same size, so only the two ranges change: no page is appended.
        if (!impl_->writer->writeRange(table->files().data,
                                       static_cast<std::uint64_t>(insertAt) * record.size(),
                                       record, error)) {
            return false;
        }
        const std::span<const std::uint8_t> service(dataStream.data(), record.size());
        if (!impl_->writer->writeRange(table->files().data, 0, service, error)) {
            return false;
        }
    }

    if (!table->indexes().empty()) {
        for (std::size_t i = 0; i < table->indexes().size(); ++i) {
            IndexEntry entry;
            entry.record = insertAt;
            if (!computeIndexKey(*table, table->indexes()[i].fields, record, indexLengths[i],
                                 entry.key, error)) {
                return false;
            }
            indexEntries[i].push_back(std::move(entry));
        }
        if (!storeIndexes(*impl_, *table, std::move(indexEntries), indexLengths, error)) {
            return false;
        }
    }

    impl_->dirty = true;
    if (!impl_->reload(error)) {
        return false;
    }
    if (newRecord != nullptr) {
        *newRecord = insertAt;
    }
    return true;
}

bool DatabaseEditor::deleteRecord(std::u16string_view tableName, std::uint32_t record,
                                  std::u16string* error) {
    const Table* table = findTable(tableName);
    if (table == nullptr) {
        setError(error, u"Таблица не найдена: " + std::u16string(tableName));
        return false;
    }
    if (table->files().data == 0) {
        setError(error, tablePrefix(table->name()) + u"нет файла данных");
        return false;
    }
    if (record == 0) {
        setError(error, tablePrefix(table->name()) +
                            u"запись 0 служебная: удалить её нельзя");
        return false;
    }
    if (record >= table->recordCount()) {
        setError(error, recordPrefix(table->name(), record) + u"в таблице " +
                            ascii(std::to_string(table->recordCount())) + u" записей");
        return false;
    }
    const std::uint32_t recordLength = table->recordLength();
    std::vector<std::uint8_t> raw(recordLength);
    if (!readObjectRange(impl_->store, table->files().data,
                         static_cast<std::uint64_t>(record) * recordLength, raw, error)) {
        return false;
    }
    if (raw[0] != 0) {
        setError(error, recordPrefix(table->name(), record) +
                            u"запись уже помечена как удалённая");
        return false;
    }

    std::vector<std::vector<IndexEntry>> indexEntries;
    std::vector<std::uint32_t> indexLengths;
    if (!table->indexes().empty() &&
        !loadIndexes(*impl_, *table, indexEntries, indexLengths, error)) {
        return false;
    }

    if (recordLength < 5) {
        setError(error, tablePrefix(table->name()) +
                            u"запись короче пяти байт: цепочка свободных записей невозможна");
        return false;
    }
    std::vector<std::uint8_t> service(recordLength);
    if (!readObjectRange(impl_->store, table->files().data, 0, service, error)) {
        return false;
    }
    if (service[0] == 0) {
        setError(error, tablePrefix(table->name()) +
                            u"запись 0 не служебная: цепочки свободных записей нет, "
                            u"удалить строку нельзя");
        return false;
    }
    const std::uint32_t nextFree = ByteReader::u32At(service, 1);
    raw[0] = 1;
    ByteWriter::u32At(raw, 1, nextFree);
    ByteWriter::u32At(service, 1, record);
    if (!impl_->writer->writeRange(table->files().data,
                                   static_cast<std::uint64_t>(record) * recordLength, raw,
                                   error)) {
        return false;
    }
    if (!impl_->writer->writeRange(table->files().data, 0, service, error)) {
        return false;
    }
    if (table->files().blob != 0) {
        impl_->blobDirty.insert(table->name());
    }

    if (!table->indexes().empty()) {
        for (std::size_t i = 0; i < table->indexes().size(); ++i) {
            std::vector<IndexEntry>& list = indexEntries[i];
            list.erase(std::remove_if(list.begin(), list.end(),
                                      [record](const IndexEntry& entry) {
                                          return entry.record == record;
                                      }),
                       list.end());
        }
        if (!storeIndexes(*impl_, *table, std::move(indexEntries), indexLengths, error)) {
            return false;
        }
    }
    impl_->dirty = true;
    return impl_->reload(error);
}

bool DatabaseEditor::createTable(const NewTableSpec& spec, TableLocations* locations,
                                 std::u16string* error) {
    const std::uint32_t pageSize = impl_->view->info().pageSize;
    std::vector<IndexBuildData> indexes(spec.indexes.size());
    for (std::size_t i = 0; i < spec.indexes.size(); ++i) {
        indexes[i].keyLength = spec.indexes[i].keyLength;
        indexes[i].unique = spec.indexes[i].unique;
    }
    std::vector<std::uint8_t> indexStream;
    if (!indexes.empty() &&
        !buildIndexObjectStream(indexes, pageSize, indexStream, error)) {
        return false;
    }

    // The objects of the new table are appended at the end of the file.  The
    // append-only writer is used on purpose: the free-page list belongs to the
    // editing writer, and a page from it is not an object yet.
    ObjectWriter appended(impl_->store);
    const auto createObject = [&](std::span<const std::uint8_t> stream,
                                  std::uint32_t* page) -> bool {
        std::uint32_t header = 0;
        if (!impl_->store->appendPages(1, &header, error)) {
            return false;
        }
        if (!appended.writeAll(header, stream, error)) {
            return false;
        }
        *page = header;
        return true;
    };
    TableLocations created;
    if (!createObject({}, &created.data)) {
        return false;
    }
    if (spec.withBlobFile && !createObject({}, &created.blob)) {
        return false;
    }
    if (!indexStream.empty() && !createObject(indexStream, &created.index)) {
        return false;
    }

    const std::string descriptor =
        withFilesNode(v8::base::toUtf8(spec.descriptor), created.data, created.blob,
                      created.index);
    if (!appendTableDescriptor(*impl_, v8::base::fromUtf8(descriptor), error)) {
        return false;
    }
    impl_->dirty = true;
    if (!impl_->reload(error)) {
        return false;
    }
    if (locations != nullptr) {
        *locations = created;
    }
    return true;
}

/// Убирает строки полей из текста дескриптора таблицы.  Дескрипторы платформы
/// и наши собственные держат каждое поле отдельной строкой с LF.
std::u16string withRemovedFields(std::u16string_view descriptor,
                                 const std::vector<std::u16string>& fieldNames) {
    std::u16string kept;
    kept.reserve(descriptor.size());
    std::size_t pos = 0;
    while (pos <= descriptor.size()) {
        const std::size_t lineEnd = descriptor.find(u'\n', pos);
        const std::u16string_view line =
            descriptor.substr(pos, lineEnd == std::u16string_view::npos ? std::u16string_view::npos
                                                                       : lineEnd - pos);
        bool drop = false;
        for (const std::u16string& name : fieldNames) {
            const std::u16string prefix = u"{\"" + name + u"\",";
            if (line.rfind(prefix, 0) == 0) {
                drop = true;
                break;
            }
        }
        if (!drop) {
            kept.append(line);
            if (lineEnd != std::u16string_view::npos) {
                kept += u'\n';
            }
        }
        if (lineEnd == std::u16string_view::npos) {
            break;
        }
        pos = lineEnd + 1;
    }
    // Удалённое поле могло быть последним в списке: тогда у предыдущего
    // остаётся висячая запятая.
    const std::size_t trailing = kept.find(u",\n}");
    if (trailing != std::u16string::npos) {
        kept.erase(trailing, 1);
    }
    return kept;
}

bool DatabaseEditor::addTableFields(std::u16string_view tableName,
                                    const std::vector<std::u16string>& fieldLines,
                                    std::u16string* error) {
    if (fieldLines.empty()) {
        return true;
    }
    const Table* table = findTable(tableName);
    if (table == nullptr) {
        setError(error, u"Таблица не найдена: " + std::u16string(tableName));
        return false;
    }
    if (table->files().data == 0) {
        setError(error, tablePrefix(table->name()) + u"нет файла данных");
        return false;
    }
    const std::uint32_t oldLength = table->recordLength();
    std::vector<std::uint8_t> oldStream;
    {
        auto reader = ObjectReader::open(impl_->store, DatabaseFormat::Version8_3_8,
                                         table->files().data, error);
        if (!reader || !reader->readAll(oldStream, error)) {
            return false;
        }
    }
    const std::u16string descriptor = withAddedFields(table->descriptor(), fieldLines);
    if (descriptor == table->descriptor()) {
        setError(error, tablePrefix(table->name()) + u"не удалось вставить поля в описание");
        return false;
    }

    // Сначала описание: после него таблица уже знает новую раскладку записи,
    // и остаётся дописать строки.  Пока строки старые, строки никто не читает.
    if (!replaceTableDescriptor(*impl_, table->name(), descriptor, error)) {
        return false;
    }
    impl_->dirty = true;
    // Между старой раскладкой и новой файл данных не делится на новую длину
    // записи, и читатель отбросил бы таблицу.  На время перестройки данных
    // в рабочей копии не остаётся: строки уже прочитаны, ниже запишем новые.
    if (!impl_->writer->writeAll(table->files().data, {}, error)) {
        return false;
    }
    if (!impl_->reload(error)) {
        return false;
    }
    const Table* updated = findTable(tableName);
    if (updated == nullptr) {
        setError(error, u"addTableFields: таблица пропала после правки описания: " +
                            std::u16string(tableName));
        return false;
    }
    const std::uint32_t newLength = updated->recordLength();
    if (newLength <= oldLength) {
        setError(error, tablePrefix(updated->name()) + u"поля не увеличили длину записи");
        return false;
    }

    if (oldStream.size() % oldLength != 0) {
        setError(error, tablePrefix(updated->name()) + u"длина записей не делит файл данных");
        return false;
    }
    const std::size_t rows = oldStream.size() / oldLength;
    std::vector<std::uint8_t> newStream(rows * newLength, std::uint8_t{0});
    for (std::size_t row = 0; row < rows; ++row) {
        std::memcpy(newStream.data() + row * newLength, oldStream.data() + row * oldLength,
                    oldLength);
    }
    // Новые поля дописываются в конец записи и получают пустые значения.
    if (!impl_->writer->writeAll(updated->files().data, newStream, error)) {
        return false;
    }
    impl_->dirty = true;
    return impl_->reload(error);
}

bool DatabaseEditor::removeTableFields(std::u16string_view tableName,
                                       const std::vector<std::u16string>& fieldNames,
                                       std::u16string* error) {
    if (fieldNames.empty()) {
        return true;
    }
    const Table* table = findTable(tableName);
    if (table == nullptr) {
        setError(error, u"Таблица не найдена: " + std::u16string(tableName));
        return false;
    }
    if (table->files().data == 0) {
        setError(error, tablePrefix(table->name()) + u"нет файла данных");
        return false;
    }
    const std::uint32_t oldLength = table->recordLength();
    const std::vector<Field> oldFields = table->fields();
    std::vector<std::uint8_t> oldStream;
    {
        auto reader = ObjectReader::open(impl_->store, DatabaseFormat::Version8_3_8,
                                         table->files().data, error);
        if (!reader || !reader->readAll(oldStream, error)) {
            return false;
        }
    }
    for (const std::u16string& name : fieldNames) {
        const Field* field = table->findField(name);
        if (field == nullptr) {
            setError(error, tablePrefix(table->name()) + u"нет поля " + name);
            return false;
        }
        for (const IndexInfo& index : table->indexes()) {
            for (const std::u16string& keyField : index.fields) {
                if (v8::base::equalsIgnoreCase(keyField, name)) {
                    setError(error, tablePrefix(table->name()) + u"поле " + name +
                                        u" входит в индекс " + index.name +
                                        u": перестроение индексов пока не поддержано");
                    return false;
                }
            }
        }
    }
    const std::u16string descriptor = withRemovedFields(table->descriptor(), fieldNames);
    if (descriptor == table->descriptor()) {
        setError(error, tablePrefix(table->name()) + u"не удалось убрать поля из описания");
        return false;
    }
    if (!replaceTableDescriptor(*impl_, table->name(), descriptor, error)) {
        return false;
    }
    impl_->dirty = true;
    // Старый поток строк не делится на новую длину записи: на время
    // перестройки рабочая копия остаётся без данных (целевой файл не тронут).
    if (!impl_->writer->writeAll(table->files().data, {}, error)) {
        return false;
    }
    if (!impl_->reload(error)) {
        return false;
    }
    const Table* updated = findTable(tableName);
    if (updated == nullptr) {
        setError(error, u"removeTableFields: таблица пропала после правки описания: " +
                            std::u16string(tableName));
        return false;
    }
    const std::uint32_t newLength = updated->recordLength();
    if (newLength >= oldLength) {
        setError(error, tablePrefix(updated->name()) + u"длина записи не уменьшилась");
        return false;
    }

    if (oldStream.size() % oldLength != 0) {
        setError(error, tablePrefix(updated->name()) + u"длина записей не делит файл данных");
        return false;
    }
    const std::size_t rows = oldStream.size() / oldLength;
    std::vector<std::uint8_t> newStream(rows * newLength, std::uint8_t{0});
    for (std::size_t row = 0; row < rows; ++row) {
        const std::uint8_t* source = oldStream.data() + row * oldLength;
        std::uint8_t* target = newStream.data() + row * newLength;
        // Первый байт записи — признак удаления; без него стёртые строки
        // «оживают» и база перестаёт открываться.
        target[0] = source[0];
        // Поля переносятся по именам: смещения после удаления сдвинулись.
        for (const Field& field : updated->fields()) {
            const auto it = std::find_if(oldFields.begin(), oldFields.end(),
                                         [&](const Field& old) {
                                             return v8::base::equalsIgnoreCase(old.name, field.name);
                                         });
            if (it == oldFields.end()) {
                continue;
            }
            if (field.offset + field.size > newLength || it->offset + it->size > oldLength) {
                setError(error, tablePrefix(updated->name()) + u"раскладка полей не сходится");
                return false;
            }
            std::memcpy(target + field.offset, source + it->offset, field.size);
        }
    }
    if (!impl_->writer->writeAll(updated->files().data, newStream, error)) {
        return false;
    }
    impl_->dirty = true;
    return impl_->reload(error);
}

bool DatabaseEditor::writeRecordRaw(std::u16string_view tableName, std::uint32_t record,                                    std::span<const std::uint8_t> bytes,
                                    std::u16string* error) {
    const Table* table = findTable(tableName);
    if (table == nullptr) {
        setError(error, u"Таблица не найдена: " + std::u16string(tableName));
        return false;
    }
    if (table->files().data == 0) {
        setError(error, tablePrefix(table->name()) + u"нет файла данных");
        return false;
    }
    if (record >= table->recordCount()) {
        setError(error, recordPrefix(table->name(), record) + u"в таблице " +
                            ascii(std::to_string(table->recordCount())) + u" записей");
        return false;
    }
    const std::uint32_t recordLength = table->recordLength();
    if (bytes.size() != recordLength) {
        setError(error, recordPrefix(table->name(), record) + u"ожидалось " +
                            ascii(std::to_string(recordLength)) + u" байт, передано " +
                            ascii(std::to_string(bytes.size())));
        return false;
    }
    if (bytes[0] != 0) {
        setError(error, recordPrefix(table->name(), record) +
                            u"признак удаления меняет только delrow");
        return false;
    }
    std::vector<std::uint8_t> current(recordLength);
    if (!readObjectRange(impl_->store, table->files().data,
                         static_cast<std::uint64_t>(record) * recordLength, current, error)) {
        return false;
    }
    if (current[0] != 0) {
        setError(error, recordPrefix(table->name(), record) + u"запись помечена как удалённая");
        return false;
    }
    if (!impl_->writer->writeRange(table->files().data,
                                   static_cast<std::uint64_t>(record) * recordLength, bytes,
                                   error)) {
        return false;
    }
    impl_->dirty = true;
    return impl_->reload(error);
}

bool DatabaseEditor::save(std::u16string* error) {
    if (!impl_->dirty) {
        impl_->store->discard();
        return true;
    }
    if (impl_->options.dryRun) {
        impl_->store->discard();
        impl_->view.reset();
        return true;
    }
    for (const std::u16string& tableName : impl_->blobDirty) {
        const Table* table = impl_->view ? impl_->view->findTable(tableName) : nullptr;
        if (table != nullptr && !compactTableBlobs(*impl_, *table, error)) {
            return false;
        }
    }
    impl_->blobDirty.clear();

    // The free-page list is written last: until then it only lives in memory,
    // so a failure anywhere above leaves the target file untouched.
    if (impl_->freePages && !impl_->freePages->flush(error)) {
        return false;
    }
    if (impl_->writer && !impl_->writer->syncHeaderPageCount(error)) {
        return false;
    }

    // The working file must be closed before it replaces the target: Windows
    // refuses to rename a file that is still open.
    impl_->view.reset();
    if (!impl_->store->commit(impl_->options.backup, error)) {
        return false;
    }
    impl_->writer.reset();
    impl_->freePages.reset();
    impl_->store.reset();
    impl_->dirty = false;
    impl_->view = Database::open(impl_->path, error);
    return impl_->view != nullptr;
}

void DatabaseEditor::discard() {
    impl_->view.reset();
    impl_->freePages.reset();
    if (impl_->store) {
        impl_->store->discard();
        impl_->store.reset();
    }
    impl_->writer.reset();
    impl_->dirty = false;
}

} // namespace v8::storage
