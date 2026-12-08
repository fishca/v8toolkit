#include "formui/form_pictures.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>

#include <vector>

#include "v8/storage/zip.h"

namespace v8::formui {
namespace {

/// Текст между `<tag>` и `</tag>` без пробелов по краям; пусто — тега нет.
QString tagText(const QString& xml, const QString& tag) {
    const QString open = QLatin1Char('<') + tag + QLatin1Char('>');
    const int begin = xml.indexOf(open);
    if (begin < 0) {
        return {};
    }
    const QString close = QStringLiteral("</") + tag + QLatin1Char('>');
    const int end = xml.indexOf(close, begin + open.size());
    if (end < 0) {
        return {};
    }
    return xml.mid(begin + open.size(), end - begin - open.size()).trimmed();
}

} // namespace

QString pictureFileNameFromDescriptor(const QString& xml) {
    const QString name = tagText(xml, QStringLiteral("xr:Abs"));
    // Описатель — чужой файл из выгрузки: имя, ведущее в другой каталог, не
    // читается, иначе картинка формы могла бы подтянуть посторонний файл.
    if (name.isEmpty() || name.contains(QLatin1Char('/')) ||
        name.contains(QLatin1Char('\\')) || name.contains(QStringLiteral(".."))) {
        return {};
    }
    return name;
}

std::ptrdiff_t bestPictureEntry(std::span<const v8::storage::ZipEntry> entries) {
    std::ptrdiff_t best = -1;
    std::ptrdiff_t fallback = -1;
    for (std::ptrdiff_t index = 0; index < std::ptrdiff_t(entries.size()); ++index) {
        const v8::storage::ZipEntry& entry = entries[std::size_t(index)];
        if (entry.name.size() < 4 || entry.data.empty()) {
            continue;
        }
        if (entry.name.compare(entry.name.size() - 4, 4, u".png") != 0) {
            continue;
        }
        if (entry.name == u"100.png") {
            return index;
        }
        if (entry.name == u"Picture.png") {
            best = index;
            continue;
        }
        if (fallback < 0) {
            fallback = index;
        }
    }
    return best >= 0 ? best : fallback;
}

QByteArray pictureImageBytes(std::span<const std::uint8_t> bytes) {
    if (bytes.empty()) {
        return {};
    }
    if (!v8::storage::looksLikeZip(bytes)) {
        return QByteArray(reinterpret_cast<const char*>(bytes.data()),
                          static_cast<int>(bytes.size()));
    }
    const std::vector<v8::storage::ZipEntry> entries = v8::storage::readZip(bytes);
    const std::ptrdiff_t best = bestPictureEntry(entries);
    if (best < 0) {
        return {};
    }
    const v8::storage::ZipEntry& entry = entries[std::size_t(best)];
    return QByteArray(reinterpret_cast<const char*>(entry.data.data()),
                      static_cast<int>(entry.data.size()));
}

QByteArray dumpPictureBytes(const QString& dumpRoot, const QString& name) {
    if (dumpRoot.isEmpty() || name.isEmpty()) {
        return {};
    }
    // Проект EDT держит коллекции в `ConfigFiles`, выгрузка Конфигуратора — в
    // корне каталога.
    const QDir root(dumpRoot);
    const QStringList prefixes = {QString(), QStringLiteral("ConfigFiles/")};
    for (const QString& prefix : prefixes) {
        const QDir ext(root.filePath(
            prefix + QStringLiteral("CommonPictures/%1/Ext").arg(name)));
        QString listed;
        QFile description(ext.filePath(QStringLiteral("Picture.xml")));
        if (description.open(QIODevice::ReadOnly)) {
            listed = pictureFileNameFromDescriptor(QString::fromUtf8(description.readAll()));
        }
        QStringList candidates;
        if (!listed.isEmpty()) {
            // Проект EDT: файл назван в описателе и лежит в подкаталоге
            // `Picture` (`Picture/Picture.zip` с вариантами под DPI) либо прямо
            // в `Ext` (`Ext/Picture.zip`, `Ext/Picture.gif` у картинок,
            // переложенных Конфигуратором).
            candidates << QStringLiteral("Picture/%1").arg(listed) << listed;
        }
        candidates << QStringLiteral("Picture.png") << QStringLiteral("Picture.bin")
                   << QStringLiteral("Picture/Picture.zip")
                   << QStringLiteral("Picture/Picture.png");
        for (const QString& candidate : candidates) {
            QFile input(ext.filePath(candidate));
            if (!input.open(QIODevice::ReadOnly)) {
                continue;
            }
            const QByteArray file = input.readAll();
            const QByteArray image = pictureImageBytes(std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(file.constData()),
                static_cast<std::size_t>(file.size())));
            if (!image.isEmpty()) {
                return image;
            }
        }
    }
    return {};
}

QString objectDescriptorForForm(const QString& formPath) {
    if (formPath.isEmpty()) {
        return {};
    }
    // Имена каталогов выгрузки сверяются без учёта регистра: на диске
    // `…/documents/…/forms/…/ext/form.xml` — это тот же каталог, что и
    // `Documents/…/Forms/…/Ext`, но сравнение `dirName() == "Ext"` его не
    // узнавало, описание объекта не подхватывалось, и подписи колонок
    // оставались именами элементов (ADR-0149).
    const auto sameDir = [](const QDir& dir, const char* name) {
        return dir.dirName().compare(QString::fromLatin1(name), Qt::CaseInsensitive) == 0;
    };
    QDir formDir = QFileInfo(formPath).absoluteDir(); // …/<Форма>/Ext
    if (!sameDir(formDir, "Ext") || !formDir.cdUp()) {
        return {};
    }
    QDir parent = formDir; // …/<Форма>
    if (!parent.cdUp()) {
        return {};
    }
    QDir collection = parent;
    QString objectName;
    if (sameDir(parent, "Forms")) {
        // Documents/<Объект>/Forms/<Форма>/Ext: имя объекта — каталог над
        // Forms, описание лежит в коллекции над ним.
        if (!collection.cdUp()) {
            return {};
        }
        objectName = collection.dirName();
        if (!collection.cdUp()) {
            return {};
        }
    } else {
        // Общие формы: CommonForms/<Имя>/Ext, описание рядом с формой.
        objectName = formDir.dirName();
    }
    const QString descriptor = collection.filePath(objectName + QStringLiteral(".xml"));
    return QFileInfo::exists(descriptor) ? descriptor : QString();
}

} // namespace v8::formui
