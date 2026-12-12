#pragma once

#include "v8/form/form.h"

#include <string_view>

namespace v8::metadata::cf {
struct TextNode;
}

namespace v8::form::detail {

/// Запись шрифта двоичной сериализации: `{7, <режим>, <флаги>, …}`.
///
/// Режимы: 0 — собственный шрифт (семейство и кегль лежат в самой записи),
/// 2 — ссылка на элемент стиля, 3 — шрифт не задан.  У ссылки за флагами
/// стоит список: `{-31}` — номер стандартного шрифта платформы
/// (`NormalTextFont` и родня), `{0, <GUID>}` — элемент стиля конфигурации.
/// Последний раскрывается по имени позже (`applyStyleNames`), поэтому здесь
/// остаётся ссылкой `style-guid:<GUID>`.
///
/// Кегль в записи — в десятых пункта: `110` — 11 pt (стиль «Увеличенный
/// полужирный шрифт БЭД», замер 8.3.27).  Так же хранит его шрифт макета MXL
/// (`mxl_reader.cpp`: `font.sizeTenthPt = height`) и `FontSpec`, поэтому
/// значение переносится в `FontSpec` без пересчёта.
///
/// `false` — узел не является записью шрифта или режим «шрифт не задан».
bool parseFontRecord(const v8::metadata::cf::TextNode& record, FontSpec* font);

/// Кегль из атрибута `height` XML-выгрузки в десятых пункта: `<Font
/// height="12">` и `<Value … height="9.8">` пишут пункты, а может и дробное
/// значение; `FontSpec` хранит десятые, как и двоичная запись.  -1 — число не
/// разобрано или равно нулю.
int fontHeightTenths(std::u16string_view points);

} // namespace v8::form::detail
