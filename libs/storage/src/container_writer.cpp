#include "v8/storage/container_writer.h"

#include <algorithm>
#include <chrono>
#include <set>

#include "v8/storage/deflate.h"

namespace v8::storage {

namespace {

constexpr std::uint32_t kPageSize = 0x200;
/// Address that means "no block": the highest value the format allows.
constexpr std::uint64_t kUndefined = 0x7fffffffULL;
/// Blocks of a container built here are single: element headers and payloads
/// fit one block each, as every module body does.
constexpr std::uint64_t kHeaderSize = 31;
/// Platform data blocks are at least one disk page: a 15-byte `info` sits in a
/// 512-byte block, a 4 KiB text gets a block of its own size (замер 8.3.27).
constexpr std::uint64_t kMinDataPage = 512;

void appendU16(std::vector<std::uint8_t>& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
}

void appendU32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

void appendU64(std::vector<std::uint8_t>& out, std::uint64_t value) {
    for (int shift = 0; shift < 64; shift += 8) {
        out.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

/// Eight hex digits of a 1C block header, lowercase as the platform writes it.
void appendHex(std::vector<std::uint8_t>& out, std::uint64_t value) {
    static constexpr char kDigits[] = "0123456789abcdef";
    char digits[8];
    for (int i = 7; i >= 0; --i) {
        digits[i] = kDigits[value & 0xf];
        value >>= 4;
    }
    out.insert(out.end(), digits, digits + 8);
}

/// `\r\n<data_size> <page_size> <next> \r\n` — the block header of both
/// layouts; a 1.6 file differs only in the width of the hex fields.
void appendBlockHeader(std::vector<std::uint8_t>& out, ContainerFormat format,
                       std::uint64_t data_size, std::uint64_t page_size, std::uint64_t next) {
    const bool wide = format == ContainerFormat::Format16;
    out.push_back('\r');
    out.push_back('\n');
    if (wide) {
        appendHex(out, data_size);
        appendHex(out, data_size >> 32);
        out.push_back(' ');
        appendHex(out, page_size);
        appendHex(out, page_size >> 32);
        out.push_back(' ');
        appendHex(out, next);
        appendHex(out, next >> 32);
        out.push_back(' ');
    } else {
        appendHex(out, data_size);
        out.push_back(' ');
        appendHex(out, page_size);
        out.push_back(' ');
        appendHex(out, next);
        out.push_back(' ');
    }
    out.push_back('\r');
    out.push_back('\n');
}

/// 1C timestamps count 100 microsecond units since 0001-01-01.
std::uint64_t currentTicks() {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    const auto msSinceEpoch = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
    return static_cast<std::uint64_t>(msSinceEpoch) * 10 + 621355968000000ULL;
}

std::uint64_t entrySize(ContainerFormat format) {
    return format == ContainerFormat::Format16 ? 24 : 12;
}

} // namespace

std::vector<std::uint8_t> buildContainer(ContainerFormat format,
                                         const std::vector<ContainerWriteElement>& elements,
                                         std::u16string* error) {
    if (format != ContainerFormat::Format15) {
        // 1.6 files carry a platform stub before the header; nothing in this
        // project needs to create one yet, and writing a wrong stub would be
        // worse than refusing (ADR-0040).
        if (error != nullptr) {
            *error = u"Сборка контейнеров 1.6 пока не поддерживается";
        }
        return {};
    }
    std::set<std::u16string> names;
    for (const ContainerWriteElement& element : elements) {
        if (element.name.empty()) {
            if (error != nullptr) {
                *error = u"У элемента контейнера нет имени";
            }
            return {};
        }
        if (!names.insert(element.name).second) {
            if (error != nullptr) {
                *error = u"Элемент «" + element.name + u"» встречается в контейнере дважды";
            }
            return {};
        }
        if (element.payload.size() > kUndefined / 2) {
            if (error != nullptr) {
                *error = u"Элемент «" + element.name + u"» слишком велик для одного блока";
            }
            return {};
        }
    }

    std::vector<std::uint8_t> out;
    appendU32(out, 0x7FFFFFFF);
    appendU32(out, kPageSize);
    appendU32(out, 1);
    appendU32(out, 0);

    const std::uint64_t tableSize = elements.size() * entrySize(format);
    if (tableSize > kUndefined) {
        if (error != nullptr) {
            *error = u"Слишком много элементов для одного контейнера";
        }
        return {};
    }
    appendBlockHeader(out, format, tableSize, tableSize, kUndefined);
    const std::size_t tableOffset = out.size();
    out.resize(out.size() + static_cast<std::size_t>(tableSize), 0);

    const std::uint64_t ticks = currentTicks();
    std::vector<std::uint8_t> header;
    for (std::size_t index = 0; index < elements.size(); ++index) {
        const ContainerWriteElement& element = elements[index];

        header.clear();
        appendU64(header, ticks);
        appendU64(header, ticks);
        appendU32(header, 0);
        for (const char16_t ch : element.name) {
            appendU16(header, static_cast<std::uint16_t>(ch));
        }
        appendU16(header, 0);
        // Платформа выравнивает тело заголовка по четыре байта.
        while (header.size() % 4 != 0) {
            header.push_back(0);
        }

        std::vector<std::uint8_t> payload = element.payload;
        if (element.compress && !payload.empty()) {
            payload = deflateStored(payload);
        }

        const std::uint64_t headerAddress = out.size();
        appendBlockHeader(out, format, header.size(), header.size(), kUndefined);
        out.insert(out.end(), header.begin(), header.end());

        std::uint64_t dataAddress = kUndefined;
        if (!payload.empty()) {
            const std::uint64_t page = std::max<std::uint64_t>(payload.size(), kMinDataPage);
            dataAddress = out.size();
            appendBlockHeader(out, format, payload.size(), page, kUndefined);
            out.insert(out.end(), payload.begin(), payload.end());
            out.resize(out.size() + static_cast<std::size_t>(page - payload.size()), 0);
        }

        // The table is written last: addresses are known only now.
        std::size_t slot = tableOffset + index * entrySize(format);
        std::vector<std::uint8_t> entry;
        // Третье поле записи — терминатор: читатели (и платформа) считают
        // элемент живым только при 0x7fffffff.
        if (format == ContainerFormat::Format16) {
            appendU64(entry, headerAddress);
            appendU64(entry, dataAddress);
            appendU64(entry, kUndefined);
        } else {
            appendU32(entry, static_cast<std::uint32_t>(headerAddress));
            appendU32(entry, static_cast<std::uint32_t>(dataAddress));
            appendU32(entry, static_cast<std::uint32_t>(kUndefined));
        }
        std::copy(entry.begin(), entry.end(), out.begin() + static_cast<std::ptrdiff_t>(slot));
    }
    return out;
}

} // namespace v8::storage
