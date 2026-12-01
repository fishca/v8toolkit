#pragma once

#include <QJsonObject>
#include <QString>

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

/// Атомарная запись через QSaveFile.  Перед записью документ валидируется,
/// чтобы на диск не попал заведомо несогласованный файл.
bool saveDocument(const FormDocument& document, const QString& path,
                  QString* error = nullptr);

bool loadDocument(const QString& path, FormDocument* document, QString* error = nullptr);

} // namespace v8::formdesign
