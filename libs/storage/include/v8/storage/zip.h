#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace v8::storage {

/// Файл внутри ZIP-архива.
struct ZipEntry {
    /// Имя записи как записано в архиве (UTF-8 → UTF-16; у 1С это
    /// `Picture.png`, `100.png`, `manifest.xml`).
    std::u16string name;
    std::vector<std::uint8_t> data;
};

/// Читает ZIP-архив: картинку 1С с масштабированием (8.3.15+) платформа
/// хранит не одним файлом, а ZIP с вариантами одного рисунка под разный DPI
/// (`85.png`, `100.png`, …, `Picture.png`) и манифестом.  Поддерживаются
/// способы хранения `stored` и `deflate`; шифрование и ZIP64 не нужны для
/// payload конфигурации и отвергаются.
///
/// Пустой результат — данные не ZIP или архив повреждён; при переданном
/// `error` причина описана по-русски.
std::vector<ZipEntry> readZip(std::span<const std::uint8_t> bytes,
                              std::u16string* error = nullptr);

/// Верно, когда данные начинаются с локального заголовка ZIP (`PK\x03\x04`).
bool looksLikeZip(std::span<const std::uint8_t> bytes);

} // namespace v8::storage
