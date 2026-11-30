// Ported from qtv8reader (MIT), original: src/core/MxlReader.h.

#pragma once

#include <cstdint>
#include <span>
#include <string>

#include "v8/mxl/mxl_document.h"

namespace v8::mxl {

// Читатель табличных документов 1С (формат MXL8: 1С 8.2/8.3, BAS).
// Поддерживается содержимое отдельного файла *.mxl и элемента контейнера
// .cf/.epf (там лежит такой же MXL-файл).
bool parseBytes(std::span<const std::uint8_t> data, Document* document,
                std::u16string* error = nullptr);

// Быстрая проверка сигнатуры (без полного разбора).
bool looksLikeMxl(std::span<const std::uint8_t> data);

} // namespace v8::mxl
