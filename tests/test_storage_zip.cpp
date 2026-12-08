#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "v8/storage/deflate.h"
#include "v8/storage/zip.h"

#include "test_framework.h"

namespace {

void appendU16(std::vector<std::uint8_t>* bytes, std::uint32_t value) {
    bytes->push_back(static_cast<std::uint8_t>(value & 0xFF));
    bytes->push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
}

void appendU32(std::vector<std::uint8_t>* bytes, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        bytes->push_back(static_cast<std::uint8_t>((value >> shift) & 0xFF));
    }
}

void appendName(std::vector<std::uint8_t>* bytes, const std::string& name) {
    for (const char ch : name) {
        bytes->push_back(static_cast<std::uint8_t>(ch));
    }
}

struct Entry {
    std::string name;
    std::vector<std::uint8_t> data;
    /// true — тело лежит в ZIP методом deflate (method 8), false — stored (0).
    bool deflated = false;
};

/// Собирает ZIP как его пишет платформа: локальный заголовок, данные, затем
/// центральный каталог и конец каталога.  Дополнительные поля и комментарии
/// не пишутся — читателю они не нужны.
std::vector<std::uint8_t> buildZip(const std::vector<Entry>& entries) {
    std::vector<std::uint8_t> zip;
    std::vector<std::uint32_t> offsets;
    std::vector<std::vector<std::uint8_t>> payloads;
    for (const Entry& entry : entries) {
        std::vector<std::uint8_t> payload =
            entry.deflated ? v8::storage::deflateStored(entry.data) : entry.data;
        offsets.push_back(static_cast<std::uint32_t>(zip.size()));
        appendU32(&zip, 0x04034b50);
        appendU16(&zip, 20);            // версия распаковки
        appendU16(&zip, 0);             // флаги
        appendU16(&zip, entry.deflated ? 8 : 0);
        appendU16(&zip, 0);             // время
        appendU16(&zip, 0);             // дата
        appendU32(&zip, 0);             // CRC: чтение его не проверяет
        appendU32(&zip, static_cast<std::uint32_t>(payload.size()));
        appendU32(&zip, static_cast<std::uint32_t>(entry.data.size()));
        appendU16(&zip, static_cast<std::uint32_t>(entry.name.size()));
        appendU16(&zip, 0);             // длина доп. поля
        appendName(&zip, entry.name);
        zip.insert(zip.end(), payload.begin(), payload.end());
        payloads.push_back(std::move(payload));
    }
    const std::uint32_t directory = static_cast<std::uint32_t>(zip.size());
    for (std::size_t index = 0; index < entries.size(); ++index) {
        appendU32(&zip, 0x02014b50);
        appendU16(&zip, 20);
        appendU16(&zip, 20);
        appendU16(&zip, 0);
        appendU16(&zip, entries[index].deflated ? 8 : 0);
        appendU16(&zip, 0);
        appendU16(&zip, 0);
        appendU32(&zip, 0);
        appendU32(&zip, static_cast<std::uint32_t>(payloads[index].size()));
        appendU32(&zip, static_cast<std::uint32_t>(entries[index].data.size()));
        appendU16(&zip, static_cast<std::uint32_t>(entries[index].name.size()));
        appendU16(&zip, 0);
        appendU16(&zip, 0);
        appendU16(&zip, 0);
        appendU16(&zip, 0);
        appendU32(&zip, 0);
        appendU32(&zip, offsets[index]);
        appendName(&zip, entries[index].name);
    }
    const std::uint32_t directorySize = static_cast<std::uint32_t>(zip.size()) - directory;
    appendU32(&zip, 0x06054b50);
    appendU16(&zip, 0);
    appendU16(&zip, 0);
    appendU16(&zip, static_cast<std::uint32_t>(entries.size()));
    appendU16(&zip, static_cast<std::uint32_t>(entries.size()));
    appendU32(&zip, directorySize);
    appendU32(&zip, directory);
    appendU16(&zip, 0);
    return zip;
}

std::vector<std::uint8_t> bytesOf(const std::string& text) {
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

std::string textOf(const std::vector<std::uint8_t>& bytes) {
    return std::string(bytes.begin(), bytes.end());
}

} // namespace

V8_TEST(zip_reads_stored_and_deflated_entries) {
    // Картинка 1С с масштабированием — ZIP с вариантами PNG: чтение должно
    // отдать имена и распакованные тела, иначе пиктограммы остаются значками
    // палитры (ADR-0136).
    const std::vector<std::uint8_t> zip = buildZip({
        {.name = "manifest.xml", .data = bytesOf("<manifest/>"), .deflated = false},
        {.name = "100.png", .data = bytesOf("PNG100"), .deflated = true},
        {.name = "Picture.png", .data = bytesOf("PNGPICTURE"), .deflated = false},
    });
    CHECK(v8::storage::looksLikeZip(zip));
    std::u16string error;
    const std::vector<v8::storage::ZipEntry> entries = v8::storage::readZip(zip, &error);
    CHECK(error.empty());
    CHECK_EQ(entries.size(), std::size_t{3});
    if (entries.size() != 3) {
        return;
    }
    CHECK_EQ(entries[0].name, u"manifest.xml");
    CHECK_EQ(textOf(entries[0].data), "<manifest/>");
    // Запись сжата deflate: тело совпадает с исходным.
    CHECK_EQ(entries[1].name, u"100.png");
    CHECK_EQ(textOf(entries[1].data), "PNG100");
    CHECK_EQ(entries[2].name, u"Picture.png");
    CHECK_EQ(textOf(entries[2].data), "PNGPICTURE");
}

V8_TEST(zip_rejects_foreign_and_broken_data) {
    // Не ZIP: картинка, сохранённая одним PNG-файлом (до 8.3.15), читается
    // как файл, а не как архив.
    const std::vector<std::uint8_t> png = bytesOf("\x89PNG\r\n\x1a\n");
    CHECK(!v8::storage::looksLikeZip(png));
    std::u16string error;
    CHECK(v8::storage::readZip(png, &error).empty());
    CHECK(!error.empty());

    // Обрезанный архив: конец каталога не найден.
    std::vector<std::uint8_t> truncated = buildZip(
        {{.name = "100.png", .data = bytesOf("PNG"), .deflated = false}});
    truncated.resize(truncated.size() - 10);
    error.clear();
    CHECK(v8::storage::readZip(truncated, &error).empty());
    CHECK(!error.empty());
}
