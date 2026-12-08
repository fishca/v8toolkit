#include "v8/storage/zip.h"

#include "v8/storage/inflate.h"

#include <algorithm>
#include <limits>

namespace v8::storage {
namespace {

constexpr std::uint32_t kLocalHeaderSignature = 0x04034b50;
constexpr std::uint32_t kCentralHeaderSignature = 0x02014b50;
constexpr std::uint32_t kEndOfCentralDirectorySignature = 0x06054b50;
constexpr std::size_t kEndOfCentralDirectorySize = 22;

std::uint16_t readU16(std::span<const std::uint8_t> bytes, std::size_t offset) {
    if (offset + 2 > bytes.size()) {
        return 0;
    }
    return static_cast<std::uint16_t>(bytes[offset]) |
           static_cast<std::uint16_t>(bytes[offset + 1] << 8);
}

std::uint32_t readU32(std::span<const std::uint8_t> bytes, std::size_t offset) {
    if (offset + 4 > bytes.size()) {
        return 0;
    }
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

/// Имя записи ZIP — UTF-8; платформа пишет его без флага UTF-8, но имена
/// (`85.png`, `manifest.xml`) в ASCII, поэтому обычное слияние байтов в
/// UTF-16 подходит для обоих случаев.
std::u16string entryName(std::span<const std::uint8_t> bytes, std::size_t offset,
                         std::size_t length) {
    std::u16string name;
    name.reserve(length);
    for (std::size_t index = 0; index < length && offset + index < bytes.size(); ++index) {
        name.push_back(static_cast<char16_t>(bytes[offset + index]));
    }
    return name;
}

void setError(std::u16string* error, std::u16string_view message) {
    if (error != nullptr) {
        *error = std::u16string(message);
    }
}

} // namespace

bool looksLikeZip(std::span<const std::uint8_t> bytes) {
    return bytes.size() >= 4 && readU32(bytes, 0) == kLocalHeaderSignature;
}

std::vector<ZipEntry> readZip(std::span<const std::uint8_t> bytes, std::u16string* error) {
    std::vector<ZipEntry> entries;
    if (bytes.size() < kEndOfCentralDirectorySize) {
        setError(error, u"Данные короче ZIP-архива");
        return entries;
    }
    // Конец центрального каталога ищем с конца: за ним может стоять
    // произвольный «хвост» (у платформы его нет, у сторонних архивов бывает).
    std::size_t end = bytes.size() - kEndOfCentralDirectorySize;
    bool found = false;
    for (std::size_t index = bytes.size() - kEndOfCentralDirectorySize;; --index) {
        if (readU32(bytes, index) == kEndOfCentralDirectorySignature) {
            end = index;
            found = true;
            break;
        }
        if (index == 0) {
            break;
        }
    }
    if (!found) {
        setError(error, u"В данных нет конца центрального каталога ZIP");
        return entries;
    }
    const std::uint16_t count = readU16(bytes, end + 10);
    const std::uint32_t directoryOffset = readU32(bytes, end + 16);
    if (count == 0 || directoryOffset >= bytes.size()) {
        setError(error, u"Центральный каталог ZIP пуст или вне данных");
        return entries;
    }
    std::size_t cursor = directoryOffset;
    for (std::uint16_t index = 0; index < count; ++index) {
        if (readU32(bytes, cursor) != kCentralHeaderSignature) {
            setError(error, u"Запись центрального каталога ZIP повреждена");
            entries.clear();
            return entries;
        }
        const std::uint16_t method = readU16(bytes, cursor + 10);
        const std::uint32_t compressedSize = readU32(bytes, cursor + 20);
        const std::uint16_t nameLength = readU16(bytes, cursor + 28);
        const std::uint16_t extraLength = readU16(bytes, cursor + 30);
        const std::uint16_t commentLength = readU16(bytes, cursor + 32);
        const std::uint32_t localOffset = readU32(bytes, cursor + 42);
        ZipEntry entry;
        entry.name = entryName(bytes, cursor + 46, nameLength);
        cursor += 46 + nameLength + extraLength + commentLength;

        if (readU32(bytes, localOffset) != kLocalHeaderSignature) {
            setError(error, u"Локальный заголовок записи ZIP повреждён");
            entries.clear();
            return entries;
        }
        const std::uint16_t localNameLength = readU16(bytes, localOffset + 26);
        const std::uint16_t localExtraLength = readU16(bytes, localOffset + 28);
        const std::size_t dataOffset =
            localOffset + 30 + localNameLength + localExtraLength;
        if (dataOffset + compressedSize > bytes.size()) {
            setError(error, u"Данные записи ZIP выходят за границы архива");
            entries.clear();
            return entries;
        }
        const std::span<const std::uint8_t> stored = bytes.subspan(dataOffset, compressedSize);
        if (method == 0) {
            entry.data.assign(stored.begin(), stored.end());
        } else if (method == 8) {
            std::optional<std::vector<std::uint8_t>> inflated =
                inflateRaw(stored, kDefaultInflateLimit, error);
            if (!inflated.has_value()) {
                setError(error, u"Не удалось распаковать запись ZIP «" + entry.name + u"»");
                entries.clear();
                return entries;
            }
            entry.data = std::move(*inflated);
        } else {
            setError(error, u"Способ сжатия записи ZIP не поддерживается: " +
                                std::u16string(1, static_cast<char16_t>(u'0' + method)));
            entries.clear();
            return entries;
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}

} // namespace v8::storage
