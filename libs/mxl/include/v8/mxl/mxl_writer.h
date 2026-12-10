// Запись табличного документа 1С.
//
// Три режима (§5.5 плана):
//   preserve — документ не менялся, отдаются исходные байты;
//   rebuild  — дерево берётся из `Document::originalRoot`, а блоки, которыми
//              владеет модель, подставляются на запомненные места;
//   build    — сборка с нуля; ждёт эталон пустого макета от платформы (P0),
//              пока честно отказывается.
//
// Раскладка текста — как у 1С (`cf::serializeText1C`), поэтому переписанный
// файл отличается от исходного только тем, что правили.

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "v8/mxl/mxl_document.h"

namespace v8::mxl {

struct WriteOptions {
    // Нетронутый документ отдаётся исходными байтами: «открыл и сохранил» не
    // может испортить макет.
    bool preserveUnchangedBytes = true;
    // Собрать заново даже нетронутый документ (проверка раскладки и тесты).
    bool forceRebuild = false;
    // Подверсия формата в заголовке; 0 — как в документе.
    int versionSub = 0;
};

// Запись документа.
//
// `original` — байты, из которых документ разобран (пусто, если документа нет);
// `changed` — были ли правки после разбора.
//
// Перед записью документ проверяется `validate`: при ошибках запись
// отклоняется с объяснением, потому что такой файл платформа не откроет.
bool writeBytes(const Document& document, std::span<const std::uint8_t> original,
                bool changed, const WriteOptions& options, std::vector<std::uint8_t>* out,
                std::u16string* error);

// Собрать тело документа текстом (без заголовка). Нужно для проверки раскладки
// и для отладки; при ошибке возвращает пустую строку.
std::u16string buildBody(const Document& document, std::u16string* error);

} // namespace v8::mxl
