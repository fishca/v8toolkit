#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <vector>

#include "v8/formdesign/form_document.h"

/// Чтение и запись формы конструктора в человекочитаемый JSON `.v8form`.
///
/// Формат версионируется отдельно от версии приложения.  Модель остаётся
/// Qt-независимой: QJson используется только на границе файла, поэтому
/// операции документа проверяются обычными unit-тестами.
namespace v8::formdesign {

inline constexpr int kFormDocumentFormatVersion = 1;
inline constexpr char kFormDocumentFormatName[] = "v8toolkit.form";

QJsonObject documentToJson(const FormDocument& document);
bool documentFromJson(const QJsonObject& object, FormDocument* document,
                      QString* error = nullptr);

/// Кодирование поддеревьев для буфера обмена.  Формат тот же, что у элементов
/// `.v8form`: при вставке копия получает новые GUID и уникальные имена
/// (`FormDocument::insertCopy`), поэтому идентификаторы в полезной нагрузке
/// служат только для разбора и не обязаны быть уникальными в документе.
QJsonArray elementsToJson(const std::vector<Element>& elements);
bool elementsFromJson(const QJsonArray& array, std::vector<Element>* elements,
                      QString* error = nullptr);

/// Атомарная запись через QSaveFile.  Перед записью документ валидируется,
/// чтобы на диск не попал заведомо несогласованный файл.
bool saveDocument(const FormDocument& document, const QString& path,
                  QString* error = nullptr);

bool loadDocument(const QString& path, FormDocument* document, QString* error = nullptr);

} // namespace v8::formdesign
