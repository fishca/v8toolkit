#pragma once

#include <QByteArray>
#include <QString>

#include <cstdint>
#include <span>

#include "v8/storage/zip.h"

namespace v8::formui {

/// Имя файла картинки из описателя выгрузки `Ext/Picture.xml`:
/// `<xr:Abs>Picture.zip</xr:Abs>`.  Пусто — описателя нет, в нём нет имени или
/// имя выводит за каталог картинки.
QString pictureFileNameFromDescriptor(const QString& xml);

/// Индекс записи с рисунком среди записей архива картинки: `100.png`, иначе
/// `Picture.png`, иначе первый PNG по порядку.  −1 — PNG в архиве нет.
std::ptrdiff_t bestPictureEntry(std::span<const v8::storage::ZipEntry> entries);

/// Байты изображения из payload картинки 1С.  С 8.3.15 «масштабируемая»
/// картинка — ZIP-архив с вариантами под DPI (`85.png`, `100.png`, …,
/// `Picture.png`), до 8.3.15 — один файл PNG.  Пусто — рисунка в данных нет.
QByteArray pictureImageBytes(std::span<const std::uint8_t> bytes);

/// Байты изображения общей картинки `<name>` из выгрузки.  Выгрузка
/// Конфигуратора кладёт файл рядом с описателем (`Ext/Picture.png`,
/// `Ext/Picture.bin`), проект EDT — в подкаталог `Ext/Picture`, и имя файла
/// записано в описателе (`Picture.zip`).  Пусто — рядом с формой картинки нет,
/// и рисуется значок палитры.
QByteArray dumpPictureBytes(const QString& dumpRoot, const QString& name);

/// Описание объекта конфигурации рядом с формой выгрузки:
/// `…/Documents/<Объект>/Forms/<Форма>/Ext/Form.xml` →
/// `…/Documents/<Объект>.xml`, для общей формы — `…/CommonForms/<Имя>.xml`.
/// Пусто — форма открыта вне выгрузки или описания рядом нет.  Имена каталогов
/// сверяются без учёта регистра: путь, набранный строчными буквами, на диске
/// ведёт в тот же каталог, и раньше описание терялось, а подписи колонок
/// оставались именами элементов (ADR-0149).
QString objectDescriptorForForm(const QString& formPath);

} // namespace v8::formui
