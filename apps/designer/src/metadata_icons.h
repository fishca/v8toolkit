#pragma once

#include <QIcon>
#include <QString>

#include "v8/metadata/configuration.h"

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
    static QIcon kindIcon(v8::metadata::ObjectKind kind);
};
