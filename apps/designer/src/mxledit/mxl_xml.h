#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "v8/mxl/mxl_document.h"

namespace v8::mxledit {

/// Разбор платформенной XML-выгрузки табличного документа
/// (`Ext/Template.xml`, схема `http://v8.1c.ru/8.2/data/spreadsheet`) в модель
/// MXL — для просмотра и как эталон смысла формата (§7.3 плана).
///
/// В выгрузке явно названы то, что в MXL-файле закодировано битами маски:
/// `fillType`, `textPlacement`, `formatIndex`, `backColor`, `borderColor`.
/// Поэтому она годится для сверки с нашей моделью.
///
/// Что не переносится в модель: рисунки (кривые, надписи, картинки) —
/// откладываются до P7 и попадают в `warnings`; стилевые цвета выгрузки
/// (`style:…`) без таблицы стилей конфигурации показываются как «Авто».
///
/// `document` получает `valid = true`, версию 8.1.12 и содержимое:
/// строки, ячейки, форматы (шрифт, рамки, выравнивание, заливка, числовой
/// формат), группы колонок, объединения и именованные области.
bool parseTemplateXml(std::u16string_view text, v8::mxl::Document* document,
                      std::vector<std::u16string>* warnings, std::u16string* error);

} // namespace v8::mxledit
