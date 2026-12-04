#pragma once

#include <QIcon>
#include <QString>

/// Иконки дерева метаданных (набор metadata-icons, MIT).
///
/// Ресурсы лежат в `:/icons/<name>_<16|24|32>.png`. Иконки кэшируются:
/// дерево перестраивается редко, но при каждом построении запрашивается
/// несколько десятков иконок.
class MetadataIcons {
public:
    static QIcon icon(const QString& name);
    static QIcon rootIcon();
    static QIcon groupIcon();
};
