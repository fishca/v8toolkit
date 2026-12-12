// Колонки реквизитов формы, состав которых задаёт платформа: список значений,
// стандартный период и компоновщик настроек.  Оба разбора — двоичный и
// выгрузки — наполняют их одинаково, поэтому имя и вид колонки не зависят от
// источника формы (ADR-0230).

#include "form_platform_columns.h"

#include <cstddef>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

namespace v8::form::detail {
/// Поля стандартного периода.  Реквизит формы такого типа не хранит колонок —
/// их состав задаёт платформа, — а поле адресует часть периода номером:
/// `ПериодДатаНачала` → `{2,{2},{1}}`, `ПериодДатаОкончания` → `{2,{2},{2}}`,
/// `ПериодВариант` → `{2,{2},{0}}`.  Выгрузка пишет путь
/// `Период.StartDate`, `Период.EndDate`, `Период.Variant`.  Номера измерены
/// по форме «Подбора документов оснований» УТ 11.5.22; реквизит без полей
/// остаётся без колонок (ADR-0220).
void fillStandardPeriodColumns(Attribute* attribute) {
    if (attribute == nullptr) {
        return;
    }
    attribute->typeHint = u"v8:StandardPeriod";
    constexpr std::u16string_view names[] = {u"Variant", u"StartDate", u"EndDate"};
    for (int id = 0; id < static_cast<int>(std::size(names)); ++id) {
        Attribute column;
        column.id = id;
        column.name = names[id];
        attribute->columns.push_back(std::move(column));
    }
}

/// Поля компоновщика настроек.  Как и у стандартного периода, состав полей
/// задаёт платформа, а поле адресует настройку номером: элементу
/// «КомпоновщикНастроекПользовательскиеНастройки» формы «Настройка отборов»
/// соответствует путь `{2,{1},{1}}`, и выгрузка пишет
/// `КомпоновщикНастроек.UserSettings`.  Из 20 путей с `SettingsComposer` в
/// выгрузке УТ 11.5.22 девятнадцать ведут в `UserSettings`; номер снят
/// замером (ADR-0227), остальные номера остаются без имён — путь тогда
/// собирается без последнего отрезка.
void fillSettingsComposerColumns(Attribute* attribute) {
    if (attribute == nullptr) {
        return;
    }
    attribute->typeHint = u"dcsset:SettingsComposer";
    Attribute column;
    column.id = 1;
    column.name = u"UserSettings";
    attribute->columns.push_back(std::move(column));
}

/// Колонки списка значений (`v8:ValueListType` выгрузки): состав задаёт
/// платформа, а поле адресует колонку номером.  Номера сняты с двух форм, где
/// поле привязано к колонке списка: «Выбор видов документов» обработки
/// «Взаимодействие МП ЭПД» (`{2,{1},{2}}` — пометка, `{2,{1},{0}}` —
/// значение) и «Настройка полей» отчёта «Поиск контрагентов» (`{2,{2},{2}}`
/// — пометка, `{2,{2},{1}}` — представление); выгрузка пишет
/// `Список.Check`, `Список.Value`, `Список.Presentation` (ADR-0229).
void fillValueListColumns(Attribute* attribute) {
    if (attribute == nullptr) {
        return;
    }
    attribute->typeHint = u"v8:ValueListType";
    constexpr std::pair<int, std::u16string_view> columns[] = {
        {0, u"Value"}, {1, u"Presentation"}, {2, u"Check"}};
    for (const auto& [id, name] : columns) {
        Attribute column;
        column.id = id;
        column.name = std::u16string(name);
        if (name == u"Check") {
            // Колонка пометки — флажок: без вида значения ячейка рисовалась бы
            // текстовой.
            column.kind = ValueKind::Boolean;
        }
        attribute->columns.push_back(std::move(column));
    }
}

} // namespace v8::form::detail