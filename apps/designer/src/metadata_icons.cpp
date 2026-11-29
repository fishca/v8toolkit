#include "metadata_icons.h"

#include <QFile>
#include <QHash>
#include <QSize>

namespace {

constexpr int kIconSizes[] = {16, 24, 32};

QString iconResource(const QString& name, int size) {
    return QStringLiteral(":/icons/%1_%2.png").arg(name).arg(size);
}

} // namespace

QIcon MetadataIcons::icon(const QString& name) {
    static QHash<QString, QIcon> cache;
    if (const auto cached = cache.constFind(name); cached != cache.constEnd()) {
        return cached.value();
    }

    QIcon result;
    for (const int size : kIconSizes) {
        const QString path = iconResource(name, size);
        if (QFile::exists(path)) {
            result.addFile(path, QSize(size, size));
        }
    }
    if (result.isNull()) {
        result.addFile(iconResource(QStringLiteral("common"), 16), QSize(16, 16));
    }
    if (result.isNull()) {
        return result;
    }

    cache.insert(name, result);
    return result;
}

QIcon MetadataIcons::rootIcon() {
    return icon(QStringLiteral("root"));
}

QIcon MetadataIcons::groupIcon() {
    return icon(QStringLiteral("group"));
}

QIcon MetadataIcons::kindIcon(v8::metadata::ObjectKind kind) {
    switch (kind) {
    case v8::metadata::ObjectKind::Catalog:
        return icon(QStringLiteral("catalog"));
    case v8::metadata::ObjectKind::Document:
        return icon(QStringLiteral("document"));
    case v8::metadata::ObjectKind::CommonModule:
        return icon(QStringLiteral("commonModule"));
    case v8::metadata::ObjectKind::Enum:
        return icon(QStringLiteral("enum"));
    }
    return icon(QStringLiteral("common"));
}
