#include "v8/storage/container.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <unordered_set>
#include <utility>

#include "v8/base/string_utils.h"
#include "v8/storage/inflate.h"

namespace v8::storage {
namespace {

constexpr std::uint64_t kBase15 = 0;
constexpr std::uint64_t kBase16 = 0x1359;

constexpr std::uint64_t kFileHeaderSize15 = 16;
constexpr std::uint64_t kFileHeaderSize16 = 20;
constexpr std::uint64_t kBlockHeaderSize15 = 31;
constexpr std::uint64_t kBlockHeaderSize16 = 55;
constexpr std::uint64_t kTocEntrySize15 = 12;
constexpr std::uint64_t kTocEntrySize16 = 24;

constexpr std::uint64_t kUndefined15 = 0x7fffffffULL;
constexpr std::uint64_t kUndefined16 = 0xffffffffffffffffULL;

/// Upper bound for one block chain; a `.cf` element is at most a few
/// megabytes, while the whole-file `.cfu` stream can be larger.
constexpr std::uint64_t kMaxBlockSize = 2ULL * 1024 * 1024 * 1024;
constexpr std::size_t kMaxTocEntries = 1'000'000;
constexpr std::uint64_t kMaxBlockPages = 1'000'000;
constexpr std::size_t kMaxElementPayload = 512 * 1024 * 1024;
constexpr std::size_t kMaxContainerFile = 2ULL * 1024 * 1024 * 1024;

bool isFormat16(ContainerFormat format) {
    return format == ContainerFormat::Format16;
}

std::uint64_t blockHeaderSize(ContainerFormat format) {
    return isFormat16(format) ? kBlockHeaderSize16 : kBlockHeaderSize15;
}

std::uint64_t fileHeaderSize(ContainerFormat format) {
    return isFormat16(format) ? kFileHeaderSize16 : kFileHeaderSize15;
}

std::uint64_t tocEntrySize(ContainerFormat format) {
    return isFormat16(format) ? kTocEntrySize16 : kTocEntrySize15;
}

std::uint64_t undefinedValue(ContainerFormat format) {
    return isFormat16(format) ? kUndefined16 : kUndefined15;
}

bool setError(std::u16string* error, std::u16string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

bool readU32(std::span<const std::uint8_t> data, std::uint64_t offset, std::uint32_t& value) {
    if (offset > data.size() || data.size() - offset < 4) {
        return false;
    }
    const auto index = static_cast<std::size_t>(offset);
    value = static_cast<std::uint32_t>(data[index]) |
            (static_cast<std::uint32_t>(data[index + 1]) << 8) |
            (static_cast<std::uint32_t>(data[index + 2]) << 16) |
            (static_cast<std::uint32_t>(data[index + 3]) << 24);
    return true;
}

bool readU64(std::span<const std::uint8_t> data, std::uint64_t offset, std::uint64_t& value) {
    std::uint32_t low = 0;
    std::uint32_t high = 0;
    if (!readU32(data, offset, low) || !readU32(data, offset + 4, high)) {
        return false;
    }
    value = (static_cast<std::uint64_t>(high) << 32) | low;
    return true;
}

int hexDigit(std::uint8_t ch) {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return -1;
}

bool parseHexField(std::span<const std::uint8_t> data, std::uint64_t offset, std::uint64_t length,
                   std::uint64_t& value, std::u16string* error) {
    if (offset > data.size() || data.size() - offset < length) {
        return setError(error, u"Шестнадцатеричное поле заголовка блока выходит за границы файла");
    }
    std::uint64_t begin = offset;
    std::uint64_t end = offset + length;
    while (begin < end && data[static_cast<std::size_t>(begin)] == ' ') {
        ++begin;
    }
    while (end > begin && data[static_cast<std::size_t>(end - 1)] == ' ') {
        --end;
    }
    if (begin == end) {
        value = 0;
        return true;
    }
    std::uint64_t result = 0;
    for (std::uint64_t i = begin; i < end; ++i) {
        const int digit = hexDigit(data[static_cast<std::size_t>(i)]);
        if (digit < 0) {
            return setError(error, u"Некорректное шестнадцатеричное поле в заголовке блока");
        }
        result = (result << 4) | static_cast<std::uint64_t>(digit);
    }
    value = result;
    return true;
}

bool parseBlockHeaderAt(std::span<const std::uint8_t> data, std::uint64_t position,
                        ContainerFormat format, std::uint64_t* data_size, std::uint64_t* page_size,
                        std::uint64_t* next_address, std::u16string* error) {
    const std::uint64_t header_size = blockHeaderSize(format);
    if (position > data.size() || data.size() - position < header_size) {
        return setError(error, u"Заголовок блока выходит за границы файла");
    }
    const std::uint64_t field_length = isFormat16(format) ? 16 : 8;
    const auto at = [&](std::uint64_t offset) {
        return data[static_cast<std::size_t>(position + offset)];
    };
    if (at(0) != 0x0d || at(1) != 0x0a || at(2 + field_length) != ' ' ||
        at(3 + field_length * 2) != ' ' || at(4 + field_length * 3) != ' ' ||
        at(header_size - 2) != 0x0d || at(header_size - 1) != 0x0a) {
        return setError(error, u"Некорректный заголовок блока");
    }
    if (!parseHexField(data, position + 2, field_length, *data_size, error) ||
        !parseHexField(data, position + 3 + field_length, field_length, *page_size, error) ||
        !parseHexField(data, position + 4 + field_length * 2, field_length, *next_address, error)) {
        return false;
    }
    return true;
}

bool inflateWithFallback(std::span<const std::uint8_t> input, std::vector<std::uint8_t>& out,
                         std::size_t max_output) {
    if (auto raw = inflateRaw(input, max_output, nullptr)) {
        out = std::move(*raw);
        return true;
    }
    if (auto wrapped = inflateZlib(input, max_output, nullptr)) {
        out = std::move(*wrapped);
        return true;
    }
    out.clear();
    return false;
}

} // namespace

std::u16string containerFormatName(ContainerFormat format) {
    switch (format) {
    case ContainerFormat::Format15:
        return u"1.5 (1C 8.0 - 8.3.15)";
    case ContainerFormat::Format16:
        return u"1.6 (1C 8.3.16+)";
    case ContainerFormat::Unknown:
        break;
    }
    return u"неизвестный формат";
}

Container::Container() = default;
Container::~Container() = default;

std::unique_ptr<Container> Container::open(const std::filesystem::path& path,
                                           std::u16string* error) {
    if (error != nullptr) {
        error->clear();
    }
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        setError(error, u"Не удалось открыть файл: " + path.u16string());
        return nullptr;
    }
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(stream)),
                                    std::istreambuf_iterator<char>());
    if (!stream.eof() && stream.fail()) {
        setError(error, u"Не удалось прочитать файл: " + path.u16string());
        return nullptr;
    }
    return fromBytes(std::move(bytes), error);
}

std::unique_ptr<Container> Container::fromBytes(std::vector<std::uint8_t> bytes,
                                                std::u16string* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (bytes.size() < kFileHeaderSize15) {
        setError(error, u"Файл слишком мал для контейнера 1C:V8");
        return nullptr;
    }

    auto container = std::unique_ptr<Container>(new Container());
    container->data_ = std::move(bytes);

    const Candidate candidates[] = {
        {ContainerFormat::Format16, kBase16},
        {ContainerFormat::Format15, kBase15},
    };

    std::u16string failures;
    const auto tryParse = [&](std::u16string* failure) {
        container->reset();
        for (const Candidate& candidate : candidates) {
            std::u16string candidate_error;
            if (container->parse(candidate, &candidate_error)) {
                return true;
            }
            if (!failure->empty()) {
                *failure += u"; ";
            }
            *failure += candidate.format == ContainerFormat::Format16 ? u"1.6: " : u"1.5: ";
            *failure += candidate_error.empty() ? u"неизвестная ошибка" : candidate_error;
        }
        return false;
    };

    std::u16string parse_failures;
    if (tryParse(&parse_failures)) {
        container->info_.file_size = container->data_.size();
        return container;
    }

    // `.cfu` stores the whole container as a single raw DEFLATE stream.
    std::vector<std::uint8_t> inflated;
    if (inflateWithFallback(container->data_, inflated, kMaxContainerFile)) {
        container->data_ = std::move(inflated);
        std::u16string inflated_failures;
        if (tryParse(&inflated_failures)) {
            container->info_.file_size = container->data_.size();
            return container;
        }
        parse_failures += u"; после распаковки: " + inflated_failures;
    }

    setError(error, u"Не удалось прочитать контейнер 1C:V8 (" + parse_failures + u")");
    return nullptr;
}

bool Container::parse(const Candidate& candidate, std::u16string* error) {
    reset();
    info_.format = candidate.format;
    info_.base_offset = candidate.base;
    const std::uint64_t base = candidate.base;
    const std::uint64_t header_size = fileHeaderSize(candidate.format);

    if (base > data_.size() || data_.size() - base < header_size) {
        return setError(error, u"заголовок файла выходит за границы");
    }
    const auto bytes = std::span<const std::uint8_t>(data_);
    if (isFormat16(candidate.format)) {
        std::uint32_t page_size = 0;
        std::uint32_t revision = 0;
        std::uint32_t reserved = 0;
        if (!readU32(bytes, base + 8, page_size) || !readU32(bytes, base + 12, revision) ||
            !readU32(bytes, base + 16, reserved)) {
            return setError(error, u"заголовок файла обрезан");
        }
        info_.page_size = page_size;
        info_.revision = revision;
        info_.reserved = reserved;
    } else {
        std::uint32_t page_size = 0;
        std::uint32_t revision = 0;
        std::uint32_t reserved = 0;
        if (!readU32(bytes, base + 4, page_size) || !readU32(bytes, base + 8, revision) ||
            !readU32(bytes, base + 12, reserved)) {
            return setError(error, u"заголовок файла обрезан");
        }
        info_.page_size = page_size;
        info_.revision = revision;
        info_.reserved = reserved;
    }

    std::vector<std::uint8_t> toc;
    if (!readBlock(header_size, toc, error)) {
        return false;
    }

    const std::uint64_t entry_size = tocEntrySize(candidate.format);
    if (entry_size == 0 || toc.empty()) {
        return setError(error, u"пустая таблица размещения элементов");
    }

    const std::span<const std::uint8_t> toc_bytes(toc);
    const std::uint64_t entry_count =
        std::min<std::uint64_t>(toc.size() / entry_size, kMaxTocEntries);
    for (std::uint64_t i = 0; i < entry_count; ++i) {
        const std::uint64_t offset = i * entry_size;
        std::uint64_t header_address = 0;
        std::uint64_t data_address = 0;
        std::uint64_t terminator = 0;
        if (isFormat16(candidate.format)) {
            if (!readU64(toc_bytes, offset, header_address) ||
                !readU64(toc_bytes, offset + 8, data_address) ||
                !readU64(toc_bytes, offset + 16, terminator)) {
                break;
            }
        } else {
            std::uint32_t header32 = 0;
            std::uint32_t data32 = 0;
            std::uint32_t terminator32 = 0;
            if (!readU32(toc_bytes, offset, header32) || !readU32(toc_bytes, offset + 4, data32) ||
                !readU32(toc_bytes, offset + 8, terminator32)) {
                break;
            }
            header_address = header32;
            data_address = data32;
            terminator = terminator32;
        }

        if (terminator != undefinedValue(candidate.format)) {
            break;
        }
        if (header_address == undefinedValue(candidate.format)) {
            continue;
        }

        std::vector<std::uint8_t> header;
        if (!readBlock(header_address, header, nullptr)) {
            continue;
        }
        ContainerElement element;
        if (!parseElement(header, element)) {
            continue;
        }
        element.header_address = header_address;
        if (data_address == undefinedValue(candidate.format)) {
            element.has_data = false;
        } else {
            element.has_data = true;
            element.data_address = data_address;
            std::uint64_t data_size = 0;
            std::uint64_t page_size = 0;
            std::uint64_t next_address = 0;
            if (readBlockHeader(data_address, &data_size, &page_size, &next_address, nullptr)) {
                element.data_size = data_size;
            }
        }
        elements_.push_back(std::move(element));
    }

    if (elements_.empty()) {
        return setError(error, u"не найдено ни одного корректного элемента");
    }
    info_.element_count = elements_.size();
    return true;
}

void Container::reset() {
    info_ = ContainerInfo();
    elements_.clear();
}

const ContainerElement* Container::at(std::size_t index) const {
    if (index >= elements_.size()) {
        return nullptr;
    }
    return &elements_[index];
}

const ContainerElement* Container::find(std::u16string_view name) const {
    for (const ContainerElement& element : elements_) {
        if (v8::base::equalsIgnoreCase(element.name, name)) {
            return &element;
        }
    }
    return nullptr;
}

bool Container::readBlock(std::uint64_t address, std::vector<std::uint8_t>& out,
                          std::u16string* error) const {
    out.clear();
    if (!isOpen()) {
        return setError(error, u"Контейнер не открыт");
    }
    const std::uint64_t header_size = blockHeaderSize(info_.format);
    if (info_.base_offset > data_.size() || address > data_.size() - info_.base_offset ||
        header_size > data_.size() - info_.base_offset - address) {
        return setError(error, u"Адрес блока вне файла");
    }

    std::uint64_t block_data_size = 0;
    std::uint64_t page_size = 0;
    std::uint64_t next_address = 0;
    if (!readBlockHeader(address, &block_data_size, &page_size, &next_address, error)) {
        return false;
    }
    if (block_data_size > kMaxBlockSize || block_data_size > data_.size()) {
        return setError(error, u"Недопустимый размер блока данных");
    }
    if (block_data_size == 0) {
        return true;
    }

    out.reserve(
        static_cast<std::size_t>(std::min<std::uint64_t>(block_data_size, 16ULL * 1024 * 1024)));

    std::unordered_set<std::uint64_t> visited;
    visited.insert(address);

    std::uint64_t remaining = block_data_size;
    std::uint64_t current = address;
    std::uint64_t pages = 0;
    while (remaining > 0) {
        if (++pages > kMaxBlockPages) {
            return setError(error, u"Слишком длинная цепочка блоков");
        }
        if (page_size == 0) {
            return setError(error, u"Нулевой размер страницы блока");
        }
        const std::uint64_t bytes_to_read = std::min(page_size, remaining);
        const std::uint64_t data_position = info_.base_offset + current + header_size;
        if (data_position > data_.size() || data_.size() - data_position < bytes_to_read) {
            return setError(error, u"Страница блока выходит за границы файла");
        }
        const auto begin = data_.begin() + static_cast<std::ptrdiff_t>(data_position);
        out.insert(out.end(), begin, begin + static_cast<std::ptrdiff_t>(bytes_to_read));
        remaining -= bytes_to_read;
        if (remaining == 0) {
            break;
        }
        if (next_address == undefinedValue(info_.format)) {
            return setError(error, u"Цепочка блоков оборвана");
        }
        if (!visited.insert(next_address).second) {
            return setError(error, u"Обнаружен цикл в цепочке блоков");
        }
        current = next_address;
        if (!readBlockHeader(current, nullptr, &page_size, &next_address, error)) {
            return false;
        }
    }
    return true;
}

bool Container::readBlockHeader(std::uint64_t address, std::uint64_t* data_size,
                                std::uint64_t* page_size, std::uint64_t* next_address,
                                std::u16string* error) const {
    if (!isOpen()) {
        return setError(error, u"Контейнер не открыт");
    }
    if (info_.base_offset > data_.size() || address > data_.size() - info_.base_offset) {
        return setError(error, u"Адрес заголовка блока вне файла");
    }
    const std::uint64_t position = info_.base_offset + address;
    std::uint64_t raw_data_size = 0;
    std::uint64_t raw_page_size = 0;
    std::uint64_t raw_next = 0;
    if (!parseBlockHeaderAt(data_, position, info_.format, &raw_data_size, &raw_page_size,
                            &raw_next, error)) {
        return false;
    }
    if (data_size != nullptr) {
        *data_size = raw_data_size;
    }
    if (page_size != nullptr) {
        *page_size = raw_page_size;
    }
    if (next_address != nullptr) {
        *next_address = raw_next;
    }
    return true;
}

bool Container::parseElement(std::span<const std::uint8_t> header,
                             ContainerElement& element) const {
    if (header.size() < 20) {
        return false;
    }
    element.header_size = header.size();
    if (!readU64(header, 0, element.creation_ticks) ||
        !readU64(header, 8, element.modification_ticks)) {
        return false;
    }
    std::uint32_t reserved = 0;
    if (!readU32(header, 16, reserved)) {
        return false;
    }
    element.reserved = reserved;

    std::u16string name;
    name.reserve(header.size() / 2);
    for (std::size_t offset = 20; offset + 1 < header.size(); offset += 2) {
        const auto code_unit =
            static_cast<char16_t>(static_cast<std::uint16_t>(header[offset]) |
                                  (static_cast<std::uint16_t>(header[offset + 1]) << 8));
        if (code_unit == 0) {
            break;
        }
        name.push_back(code_unit);
    }
    if (name.empty()) {
        return false;
    }
    element.name = std::move(name);
    return true;
}

bool Container::readData(const ContainerElement& element, std::vector<std::uint8_t>& out,
                         std::u16string* error) const {
    out.clear();
    if (!isOpen()) {
        return setError(error, u"Контейнер не открыт");
    }
    if (!element.has_data) {
        return true;
    }
    return readBlock(element.data_address, out, error);
}

bool Container::readPayload(const ContainerElement& element, std::vector<std::uint8_t>& out,
                            bool* compressed, std::u16string* error) const {
    out.clear();
    if (compressed != nullptr) {
        *compressed = false;
    }
    std::vector<std::uint8_t> raw;
    if (!readData(element, raw, error)) {
        return false;
    }
    if (raw.empty()) {
        return true;
    }
    std::vector<std::uint8_t> inflated;
    if (inflateWithFallback(raw, inflated, kMaxElementPayload)) {
        if (compressed != nullptr) {
            *compressed = true;
        }
        out = std::move(inflated);
        return true;
    }
    out = std::move(raw);
    return true;
}

std::unique_ptr<Container> Container::openNested(const ContainerElement& element,
                                                 std::u16string* error) const {
    std::vector<std::uint8_t> payload;
    if (!readPayload(element, payload, nullptr, error)) {
        return nullptr;
    }
    if (!looksLikeContainer(payload, nullptr)) {
        setError(error, u"Элемент «" + element.name + u"» не является контейнером");
        return nullptr;
    }
    return fromBytes(std::move(payload), error);
}

bool Container::looksLikeContainer(std::span<const std::uint8_t> data, ContainerFormat* format) {
    if (format != nullptr) {
        *format = ContainerFormat::Unknown;
    }
    const Candidate probes[] = {
        {ContainerFormat::Format16, kBase16},
        {ContainerFormat::Format15, kBase15},
    };
    for (const Candidate& probe : probes) {
        const std::uint64_t position = probe.base + fileHeaderSize(probe.format);
        std::uint64_t data_size = 0;
        std::uint64_t page_size = 0;
        std::uint64_t next_address = 0;
        if (parseBlockHeaderAt(data, position, probe.format, &data_size, &page_size, &next_address,
                               nullptr)) {
            if (format != nullptr) {
                *format = probe.format;
            }
            return true;
        }
    }
    return false;
}

std::int64_t Container::ticksToUnixMilliseconds(std::uint64_t ticks) {
    if (ticks == 0) {
        return 0;
    }
    // 1C stores 100 microsecond units from 0001-01-01; the Unix epoch starts
    // 621355968000000 such units later.
    constexpr std::uint64_t kUnitsToUnixEpoch = 621355968000000ULL;
    if (ticks >= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        return 0;
    }
    const auto signed_ticks = static_cast<std::int64_t>(ticks);
    const auto epoch = static_cast<std::int64_t>(kUnitsToUnixEpoch);
    return (signed_ticks - epoch) / 10;
}

} // namespace v8::storage
