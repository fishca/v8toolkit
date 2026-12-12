#pragma once

#include "v8/form/form.h"

/// Колонки реквизитов формы, состав которых задаёт платформа, а не запись
/// формы: список значений (`v8:ValueListType`), стандартный период
/// (`v8:StandardPeriod`) и компоновщик настроек (`dcsset:SettingsComposer`).
///
/// Двоичная запись адресует такие колонки номером (`{2,{2},{1}}`), выгрузка —
/// путём (`Период.StartDate`), и ни один формат не хранит имени колонки.
/// Заполнение вынесено из разбора двоичной формы, чтобы оба разбора ставили
/// одно и то же: без него поле из выгрузки оставалось без вида значения, и
/// пометка списка рисовалась бы текстовым полем вместо флажка (ADR-0230).
namespace v8::form::detail {

/// Поля стандартного периода: `Variant` (0), `StartDate` (1), `EndDate` (2).
void fillStandardPeriodColumns(Attribute* attribute);

/// Поля компоновщика настроек: `UserSettings` (1).
void fillSettingsComposerColumns(Attribute* attribute);

/// Колонки списка значений: `Value` (0), `Presentation` (1), `Check` (2);
/// у пометки вид значения — булево.
void fillValueListColumns(Attribute* attribute);

} // namespace v8::form::detail
