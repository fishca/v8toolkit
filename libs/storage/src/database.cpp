#include "v8/storage/database.h"

#include <cstring>
#include <string>
#include <vector>

#include "object_reader.h"
#include "v8/base/string_utils.h"
#include "v8/storage/bytes.h"
#include "v8/storage/page_file.h"

namespace v8::storage {
namespace {

constexpr std::uint32_t kLegacyPageSize = 4096;
constexpr std::uint32_t kRootObjectBlock = 2;

bool setError(std::u16string* error, std::u16string text) {
    if (error != nullptr) {
        *error = std::move(text);
    }
    return false;
}

std::u16string ascii(std::string_view text) {
    return std::u16string(text.begin(), text.end());
}

std::u16string versionString(std::span<const std::uint8_t> bytes) {
    std::u16string text;
    for (std::size_t i = 0; i < 4; ++i) {
        if (!text.empty()) {
            text.push_back(u'.');
        }
        text += ascii(std::to_string(bytes[i]));
    }
    return text;
}

std::u16string localeFrom(std::span<const std::uint8_t> bytes) {
    std::size_t end = 0;
    while (end < bytes.size() && bytes[end] != 0) {
        ++end;
    }
    return base::fromUtf8(
        std::string_view(reinterpret_cast<const char*>(bytes.data()), end));
}

} // namespace

struct Database::Impl {
    std::filesystem::path path;
    DatabaseInfo info;
    std::shared_ptr<PageFile> file;
    std::vector<std::unique_ptr<Table>> tables;
};

std::u16string databaseFormatName(DatabaseFormat format) {
    switch (format) {
    case DatabaseFormat::Legacy:
        return u"8.0-8.2";
    case DatabaseFormat::Version8_3_8:
        return u"8.3.8";
    case DatabaseFormat::Unknown:
        return {};
    }
    return {};
}

Database::Database(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Database::~Database() = default;

std::unique_ptr<Database> Database::open(const std::filesystem::path& path,
                                         std::u16string* error) {
    auto file = PageFile::open(path, error);
    if (!file) {
        return nullptr;
    }
    if (file->byteSize() < 24) {
        setError(error, u"Файл базы слишком короткий для заголовка: " + path.u16string());
        return nullptr;
    }

    std::vector<std::uint8_t> header(24);
    if (!file->readAt(0, header, error)) {
        return nullptr;
    }
    if (std::memcmp(header.data(), "1CDBMSV8", 8) != 0) {
        setError(error, u"Файл не является базой 1С: неверная сигнатура");
        return nullptr;
    }

    const std::uint8_t* versionBytes = header.data() + 8;
    const unsigned major = versionBytes[0];
    const unsigned minor = versionBytes[1];
    const unsigned patch = versionBytes[2];
    const std::u16string versionText = versionString(std::span(versionBytes, 4));

    DatabaseFormat format = DatabaseFormat::Unknown;
    if (major == 8 && minor == 3 && patch >= 8) {
        format = DatabaseFormat::Version8_3_8;
    } else if (major == 8 && minor <= 2) {
        format = DatabaseFormat::Legacy;
    } else {
        setError(error, u"Неподдерживаемая версия базы 1С: " + versionText);
        return nullptr;
    }

    const std::uint32_t pageCount = ByteReader::u32At(header, 12);
    const std::uint32_t pageSize =
        format == DatabaseFormat::Legacy ? kLegacyPageSize : ByteReader::u32At(header, 20);
    if (pageSize < 512 || pageSize > 65536 || (pageSize & (pageSize - 1)) != 0) {
        setError(error, u"Некорректный размер страницы базы: " + ascii(std::to_string(pageSize)));
        return nullptr;
    }
    if (file->byteSize() != static_cast<std::uint64_t>(pageCount) * pageSize) {
        setError(error, u"Размер файла базы не соответствует числу страниц в заголовке");
        return nullptr;
    }
    file->setPageSize(pageSize);

    auto impl = std::make_unique<Impl>();
    impl->path = path;
    impl->file = file;
    impl->info.format = format;
    impl->info.versionText = versionText;
    impl->info.pageSize = pageSize;
    impl->info.pageCount = pageCount;
    impl->info.fileSize = file->byteSize();

    auto root = ObjectReader::open(file, format, kRootObjectBlock, error);
    if (!root) {
        return nullptr;
    }
    std::vector<std::uint8_t> rootData;
    if (format == DatabaseFormat::Version8_3_8) {
        // The root file of 8.3.8 is a blob chain; chunk 0 is the chain head.
        if (!root->readBlob(1, root->length(), rootData, error)) {
            return nullptr;
        }
    } else if (!root->readAll(rootData, error)) {
        return nullptr;
    }

    // "8.0" root objects store an eight-byte locale, later versions 32 bytes.
    const std::size_t localeSize = (major == 8 && minor == 0) ? 8 : 32;
    if (rootData.size() < localeSize + 4) {
        setError(error, u"Корневой объект базы слишком короткий");
        return nullptr;
    }
    impl->info.locale = localeFrom(std::span(rootData.data(), localeSize));

    const std::int32_t tableCount =
        static_cast<std::int32_t>(ByteReader::u32At(rootData, localeSize));
    if (tableCount < 0 || tableCount > 100000) {
        setError(error, u"Некорректное число таблиц в корневом объекте базы");
        return nullptr;
    }
    const std::size_t offsetsStart = localeSize + 4;
    if (rootData.size() < offsetsStart + static_cast<std::size_t>(tableCount) * 4) {
        setError(error, u"Список таблиц в корневом объекте базы обрезан");
        return nullptr;
    }

    for (std::int32_t i = 0; i < tableCount; ++i) {
        const std::uint32_t block =
            ByteReader::u32At(rootData, offsetsStart + static_cast<std::size_t>(i) * 4);
        auto table = std::make_unique<Table>();
        std::u16string tableError;
        bool ok = false;
        if (format == DatabaseFormat::Version8_3_8) {
            std::vector<std::uint8_t> descriptor;
            if (root->readBlob(block, root->length(), descriptor, &tableError) &&
                !descriptor.empty()) {
                const std::string_view text(
                    reinterpret_cast<const char*>(descriptor.data()), descriptor.size());
                ok = table->initFromDescription(text, format, file, &tableError);
            }
        } else {
            if (auto descriptorObject = ObjectReader::open(file, format, block, &tableError)) {
                std::vector<std::uint8_t> raw;
                if (descriptorObject->readAll(raw, &tableError)) {
                    const std::u16string text = decodeUtf16LePadded(raw);
                    ok = table->initFromDescription(base::toUtf8(text), format, file,
                                                    &tableError);
                }
            }
        }
        if (!ok) {
            impl->info.warnings.push_back(u"Таблица " + ascii(std::to_string(i + 1)) +
                                          u" пропущена: " + tableError);
            continue;
        }
        impl->tables.push_back(std::move(table));
    }

    impl->info.tableCount = impl->tables.size();
    return std::unique_ptr<Database>(new Database(std::move(impl)));
}

const DatabaseInfo& Database::info() const {
    return impl_->info;
}

const std::filesystem::path& Database::path() const {
    return impl_->path;
}

const std::vector<std::unique_ptr<Table>>& Database::tables() const {
    return impl_->tables;
}

const Table* Database::findTable(std::u16string_view name) const {
    for (const auto& table : impl_->tables) {
        if (base::equalsIgnoreCase(table->name(), name)) {
            return table.get();
        }
    }
    return nullptr;
}

} // namespace v8::storage
