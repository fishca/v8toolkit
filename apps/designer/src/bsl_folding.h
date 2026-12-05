#pragma once

#include <QString>
#include <QVector>

namespace v8::bsl {

/// Вид сворачиваемого блока BSL.
enum class FoldKind {
    Comment,
    Procedure,
    Function,
    Loop,
    Condition,
    Region,
};

struct FoldRegion {
    /// Номера строк с нуля; `startLine` всегда остаётся видимой.
    int startLine = 0;
    int endLine = 0;
    FoldKind kind = FoldKind::Comment;
    QString title;
};

/// Возвращает вложенные блоки сворачивания для текста модуля:
/// последовательности комментариев, процедуры/функции, циклы, условия и
/// области `#Область … #КонецОбласти`.  Строки внутри строковых литералов и
/// комментариев не считаются кодом.
QVector<FoldRegion> foldRegions(const QString& text);

} // namespace v8::bsl
