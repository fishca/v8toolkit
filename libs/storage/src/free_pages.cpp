#include "v8/storage/free_pages.h"

#include <algorithm>
#include <string_view>
#include <unordered_set>

#include "v8/storage/bytes.h"

namespace v8::storage {
namespace {

/// Signature and allocation level of the 8.3.8 free-page object: the same
/// 32-bit type word as the data objects, but with 0xFF as the second byte.
constexpr std::uint32_t kFreePageType = 0x0000FF1C;
/// Type, count and version; the allocation table starts right after them.
constexpr std::size_t kFreeHeaderSize = 12;
/// The object itself, the file header and the root object are never free.
constexpr std::uint32_t kFirstReusablePage = 3;

std::u16string ascii(std::string_view text) {
    return std::u16string(text.begin(), text.end());
}

std::u16string number(std::uint64_t value) {
    return ascii(std::to_string(value));
}

std::u16string hex32(std::uint32_t value) {
    constexpr char digits[] = "0123456789abcdef";
    std::u16string text = u"0x";
    for (int shift = 28; shift >= 0; shift -= 4) {
        text.push_back(static_cast<char16_t>(digits[(value >> shift) & 0xF]));
    }
    return text;
}

void setError(std::u16string* error, std::u16string text) {
    if (error != nullptr) {
        *error = std::move(text);
    }
}

} // namespace

std::uint64_t freePageEntriesPerFatPage(std::uint32_t pageSize) {
    return pageSize / 4;
}

std::uint64_t freePageFatPagesLimit(std::uint32_t pageSize) {
    return pageSize / 4 >= 3 ? pageSize / 4 - 3 : 0;
}

std::uint64_t freePageCapacity(std::uint32_t pageSize) {
    return freePageFatPagesLimit(pageSize) * freePageEntriesPerFatPage(pageSize);
}

bool readFreePageList(std::shared_ptr<PageSource> file, FreePageList& list,
                      std::u16string* error) {
    list = FreePageList{};
    if (file == nullptr || file->pageSize() == 0) {
        setError(error, u"Файл базы не открыт или размер страницы не определён");
        return false;
    }
    const std::uint32_t pageSize = file->pageSize();
    if (pageSize < kFreeHeaderSize) {
        setError(error, u"Размер страницы меньше шапки списка свободных страниц");
        return false;
    }
    if (file->pageCount() < 3) {
        setError(error, u"В файле базы нет страницы списка свободных страниц");
        return false;
    }

    std::vector<std::uint8_t> header(pageSize);
    if (!file->readPage(1, header, error)) {
        return false; // readPage describes the failure
    }
    const std::uint32_t type = ByteReader::u32At(header, 0);
    if (type != kFreePageType) {
        setError(error,
                 u"Страница 1 не является списком свободных страниц 8.3.8: тип " + hex32(type));
        return false;
    }

    list.count = ByteReader::u32At(header, 4);
    list.version = ByteReader::u32At(header, 8);

    const std::uint64_t capacity = freePageCapacity(pageSize);
    if (list.count > capacity) {
        setError(error, u"Список свободных страниц больше ёмкости объекта: " + number(list.count) +
                            u" записей при максимуме " + number(capacity));
        return false;
    }

    const std::uint64_t entriesPerPage = freePageEntriesPerFatPage(pageSize);
    const std::uint64_t fatPagesNeeded =
        list.count == 0 ? 0 : (list.count + entriesPerPage - 1) / entriesPerPage;
    if (fatPagesNeeded > freePageFatPagesLimit(pageSize)) {
        setError(error, u"Список свободных страниц не помещается в таблицу размещения объекта");
        return false;
    }
    list.fatPages.reserve(static_cast<std::size_t>(fatPagesNeeded));
    for (std::uint64_t i = 0; i < fatPagesNeeded; ++i) {
        const std::uint32_t page = ByteReader::u32At(header, kFreeHeaderSize + i * 4);
        if (page == 0) {
            setError(error, u"Таблица размещения списка оборвана: нет страницы " + number(i + 1));
            return false;
        }
        if (page >= file->pageCount()) {
            setError(error, u"Страница таблицы размещения списка за пределами файла: " +
                                number(page));
            return false;
        }
        if (std::find(list.fatPages.begin(), list.fatPages.end(), page) != list.fatPages.end()) {
            setError(error, u"Таблица размещения списка повторяет страницу " + number(page));
            return false;
        }
        list.fatPages.push_back(page);
    }

    list.pages.reserve(list.count);
    std::unordered_set<std::uint32_t> seen;
    seen.reserve(list.count);
    std::vector<std::uint8_t> fatPage;
    std::uint32_t loadedFatPage = 0;
    bool fatPageLoaded = false;
    for (std::uint32_t k = 0; k < list.count; ++k) {
        const std::size_t fatIndex = static_cast<std::size_t>(k / entriesPerPage);
        if (fatIndex >= list.fatPages.size()) {
            setError(error, u"Запись списка за пределами таблицы размещения");
            return false;
        }
        const std::uint32_t fatPageNumber = list.fatPages[fatIndex];
        if (!fatPageLoaded || loadedFatPage != fatPageNumber) {
            if (!file->readPage(fatPageNumber, fatPage, error)) {
                return false; // readPage describes the failure
            }
            loadedFatPage = fatPageNumber;
            fatPageLoaded = true;
        }
        const std::size_t offset =
            static_cast<std::size_t>(k % entriesPerPage) * 4;
        const std::uint32_t page = ByteReader::u32At(fatPage, offset);
        if (page >= file->pageCount()) {
            setError(error, u"Запись " + number(k) + u" списка ссылается за пределы файла: " +
                                number(page));
            return false;
        }
        if (page < kFirstReusablePage) {
            setError(error, u"Запись " + number(k) + u" списка указывает на служебную страницу " +
                                number(page));
            return false;
        }
        if (std::find(list.fatPages.begin(), list.fatPages.end(), page) != list.fatPages.end()) {
            setError(error, u"Запись " + number(k) +
                                u" списка указывает на собственную таблицу размещения: " +
                                number(page));
            return false;
        }
        if (!seen.insert(page).second) {
            setError(error, u"Запись " + number(k) + u" списка повторяет страницу " + number(page));
            return false;
        }
        list.pages.push_back(page);
    }
    return true;
}

} // namespace v8::storage
