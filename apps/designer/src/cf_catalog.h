#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

/// Коллекции метаданных 1С:8 в порядке конфигуратора 1С.
///
/// Порядок коллекций в файле произвольный, а конфигуратор 1С показывает их
/// всегда одинаково: сначала группа «Общие», затем верхний уровень. Пустые
/// стандартные ветки он тоже показывает, поэтому каталог нужен и для
/// заглушек — у них нет ни объектов, ни текста в файле.
///
/// GUID-ы, названия и порядок веток портированы из `qtv8reader` (MIT).
namespace CfCatalog {

/// Описание коллекции метаданных: GUID, название ветки дерева и вид объекта.
struct CategoryInfo {
    QString guid;
    QString title;
    QString typeTitle;
};

/// Известные коллекции: сначала «Общие», затем верхний уровень, затем
/// подветки «Документов».
const QVector<CategoryInfo>& categories();

/// Описание коллекции по GUID (nullptr, если коллекция неизвестна).
const CategoryInfo* category(const QString& guid);

/// Ветки группы «Общие» в порядке 1С.
const QStringList& commonOrder();

/// Ветки верхнего уровня в порядке 1С.
const QStringList& topLevelOrder();

/// Ветки «Общих», которые 1С показывает даже пустыми: без устаревших
/// «Интерфейсов».
const QStringList& commonVisibleBranches();

/// «Нумераторы» и «Последовательности»: 1С показывает их первыми
/// подветками «Документов».
const QStringList& documentsChildOrder();

bool isCommon(const QString& guid);
bool isDocuments(const QString& guid);

} // namespace CfCatalog
