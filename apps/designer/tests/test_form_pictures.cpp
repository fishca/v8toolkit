#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <vector>

#include "formui/form_pictures.h"
#include "v8/storage/zip.h"

#include "test_framework.h"

namespace {

/// Пишет файл в выгрузку, создавая каталоги: тесту нужен тот же расклад, что
/// у выгрузки Конфигуратора и проекта EDT.
bool writeFile(const QString& root, const QString& relative, const QByteArray& bytes) {
    const QString path = QDir(root).filePath(relative);
    const QDir parent = QFileInfo(path).absoluteDir();
    if (!parent.exists() && !QDir().mkpath(parent.absolutePath())) {
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    return file.write(bytes) == bytes.size();
}

v8::storage::ZipEntry entry(const char16_t* name, const char* data) {
    const std::string text(data);
    return {.name = name, .data = std::vector<std::uint8_t>(text.begin(), text.end())};
}

QByteArray dataOf(const std::vector<v8::storage::ZipEntry>& entries, std::ptrdiff_t index) {
    if (index < 0) {
        return {};
    }
    const std::vector<std::uint8_t>& data = entries[std::size_t(index)].data;
    return QByteArray(reinterpret_cast<const char*>(data.data()), int(data.size()));
}

} // namespace

V8_TEST(form_pictures_descriptor_names_the_file) {
    // Проект EDT называет файл картинки в описателе: `Ext/Picture.xml` →
    // `<xr:Abs>Picture.zip</xr:Abs>`.  Без этого имени ZIP в `Ext/Picture`
    // не находится, и пиктограмма остаётся значком палитры (ADR-0140).
    const QString descriptor = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<ExtPicture xmlns:xr=\"http://v8.1c.ru/8.3/xcf/readable\">\n"
        "\t<Picture>\n"
        "\t\t<xr:Abs>Picture.zip</xr:Abs>\n"
        "\t\t<xr:LoadTransparent>false</xr:LoadTransparent>\n"
        "\t</Picture>\n"
        "</ExtPicture>\n");
    CHECK_EQ(v8::formui::pictureFileNameFromDescriptor(descriptor),
             QStringLiteral("Picture.zip"));

    // Описателя нет или имени в нём нет — пусто, дальше ищутся стандартные
    // имена файлов.
    CHECK(v8::formui::pictureFileNameFromDescriptor(QStringLiteral("<ExtPicture/>")).isEmpty());
    CHECK(v8::formui::pictureFileNameFromDescriptor(QString()).isEmpty());
    // Имя, ведущее в другой каталог, не читается: это чужой файл выгрузки.
    CHECK(v8::formui::pictureFileNameFromDescriptor(
              QStringLiteral("<xr:Abs>../secret.png</xr:Abs>")).isEmpty());
    CHECK(v8::formui::pictureFileNameFromDescriptor(
              QStringLiteral("<xr:Abs>sub/dir.png</xr:Abs>")).isEmpty());
}

V8_TEST(form_pictures_best_variant_is_100) {
    // Вариант `100.png` — ровно тот размер, что платформа рисует на панели:
    // остальные варианты архива — он же под DPI.
    const std::vector<v8::storage::ZipEntry> with100 = {
        entry(u"manifest.xml", "<manifest/>"),
        entry(u"85.png", "SMALL"),
        entry(u"100.png", "BASE"),
        entry(u"125.png", "LARGE"),
    };
    const std::ptrdiff_t best = v8::formui::bestPictureEntry(with100);
    CHECK_EQ(best, std::ptrdiff_t{2});
    CHECK_EQ(dataOf(with100, best), QByteArray("BASE"));

    // Без `100.png` берётся `Picture.png` — рисунок «как есть».
    const std::vector<v8::storage::ZipEntry> withPicture = {
        entry(u"85.png", "SMALL"),
        entry(u"Picture.png", "PICTURE"),
        entry(u"125.png", "LARGE"),
    };
    CHECK_EQ(v8::formui::bestPictureEntry(withPicture), std::ptrdiff_t{1});
    // Ни `100.png`, ни `Picture.png` — первый PNG по порядку.
    const std::vector<v8::storage::ZipEntry> plain = {
        entry(u"manifest.xml", "<manifest/>"),
        entry(u"85.png", "SMALL"),
        entry(u"125.png", "LARGE"),
    };
    CHECK_EQ(v8::formui::bestPictureEntry(plain), std::ptrdiff_t{1});
    // PNG нет вовсе — картинки в архиве нет.
    const std::vector<v8::storage::ZipEntry> withoutPng = {
        entry(u"manifest.xml", "<manifest/>"),
    };
    CHECK_EQ(v8::formui::bestPictureEntry(withoutPng), std::ptrdiff_t{-1});
}

V8_TEST(form_pictures_descriptor_lookup_ignores_path_case) {
    // Описание объекта (`Documents/<Объект>.xml`) подхватывается и тогда, когда
    // путь к форме набран строчными буквами: на диске это тот же каталог, но
    // сравнение имён `Ext`/`Forms` учитывало регистр, описание терялось, и
    // подписи колонок оставались именами элементов — «ПрочиеРасходыСодержание»
    // вместо «Содержание» (ADR-0149).
    QTemporaryDir project;
    CHECK(project.isValid());
    const QString root = project.path();
    CHECK(writeFile(root, QStringLiteral("Documents/АвансовыйОтчет/Forms/ФормаДокумента/Ext/"
                                         "Form.xml"),
                    QByteArray("<Form/>")));
    CHECK(writeFile(root, QStringLiteral("Documents/АвансовыйОтчет.xml"),
                    QByteArray("<MetaDataObject/>")));
    CHECK(writeFile(root, QStringLiteral("CommonForms/Общая/Ext/Form.xml"),
                    QByteArray("<Form/>")));
    CHECK(writeFile(root, QStringLiteral("CommonForms/Общая.xml"),
                    QByteArray("<MetaDataObject/>")));

    const QString canonical = QDir(root).filePath(
        QStringLiteral("Documents/АвансовыйОтчет/Forms/ФормаДокумента/Ext/Form.xml"));
    CHECK_EQ(v8::formui::objectDescriptorForForm(canonical),
             QDir(root).filePath(QStringLiteral("Documents/АвансовыйОтчет.xml")));

    // Общая форма: описание лежит в коллекции, а не в каталоге объекта.
    CHECK_EQ(v8::formui::objectDescriptorForForm(QDir(root).filePath(
                 QStringLiteral("CommonForms/Общая/Ext/Form.xml"))),
             QDir(root).filePath(QStringLiteral("CommonForms/Общая.xml")));

    // Строчные буквы в пути — тот же каталог там, где файловая система
    // регистр не различает (Windows); на регистрозависимой системе такого
    // пути просто нет, и проверять нечего.
    const QString lower = QDir(root).filePath(
        QStringLiteral("documents/авансовыйотчет/forms/формадокумента/ext/form.xml"));
    if (QFileInfo::exists(lower)) {
        CHECK_EQ(v8::formui::objectDescriptorForForm(lower),
                 QDir(root).filePath(QStringLiteral("documents/авансовыйотчет.xml")));
    }

    // Форма в выгрузке без описания рядом и форма вовсе вне выгрузки: пусто,
    // ошибки нет.
    CHECK(writeFile(root, QStringLiteral("Documents/БезОписания/Forms/Форма/Ext/Form.xml"),
                    QByteArray("<Form/>")));
    CHECK(v8::formui::objectDescriptorForForm(QDir(root).filePath(
              QStringLiteral("Documents/БезОписания/Forms/Форма/Ext/Form.xml")))
              .isEmpty());
    CHECK(v8::formui::objectDescriptorForForm(QStringLiteral("C:/nowhere/Form.xml")).isEmpty());
    CHECK(v8::formui::objectDescriptorForForm(QString()).isEmpty());
}

V8_TEST(form_pictures_from_dump_paths) {
    // Картинка рядом с формой: выгрузка Конфигуратора кладёт `Ext/Picture.png`,
    // проект EDT — файл из описателя в подкаталоге `Ext/Picture`, а
    // переложенные Конфигуратором картинки — прямо в `Ext` (ADR-0140).
    QTemporaryDir project;
    CHECK(project.isValid());
    const QString root = project.path();
    const QByteArray png("PNGDATA");

    // Сначала — корень выгрузки Конфигуратора.
    CHECK(writeFile(root, QStringLiteral("CommonPictures/Отчеты/Ext/Picture.png"), png));
    CHECK_EQ(v8::formui::dumpPictureBytes(root, QStringLiteral("Отчеты")), png);
    // Картинки, которой рядом нет, — нет: остаётся значок палитры.
    CHECK(v8::formui::dumpPictureBytes(root, QStringLiteral("ЗаполнитьФорму")).isEmpty());

    // Проект EDT: коллекции в `ConfigFiles`, а файл назван описателем и лежит
    // в подкаталоге `Picture`.
    CHECK(writeFile(root,
                    QStringLiteral("ConfigFiles/CommonPictures/ЗаполнитьФорму/Ext/Picture.xml"),
                    QByteArray("<ExtPicture><Picture><xr:Abs>Picture.zip</xr:Abs>"
                               "</Picture></ExtPicture>")));
    CHECK(writeFile(root,
                    QStringLiteral("ConfigFiles/CommonPictures/ЗаполнитьФорму/Ext/Picture/"
                                   "Picture.zip"),
                    QByteArray("FAKEZIP")));
    // Не ZIP — читается как одиночный файл (старые картинки до 8.3.15).
    CHECK_EQ(v8::formui::dumpPictureBytes(root, QStringLiteral("ЗаполнитьФорму")),
             QByteArray("FAKEZIP"));

    // Файл из описателя прямо в `Ext`: так в выгрузке БП лежат `СтрелкаВправо`
    // (ZIP) и `ДлительнаяОперация48` (GIF, формат заголовок payload не хранит).
    CHECK(writeFile(root,
                    QStringLiteral("ConfigFiles/CommonPictures/СтрелкаВправо/Ext/Picture.xml"),
                    QByteArray("<ExtPicture><Picture><xr:Abs>Picture.zip</xr:Abs>"
                               "</Picture></ExtPicture>")));
    CHECK(writeFile(root, QStringLiteral("ConfigFiles/CommonPictures/СтрелкаВправо/Ext/"
                                         "Picture.zip"),
                    QByteArray("ARROWZIP")));
    CHECK_EQ(v8::formui::dumpPictureBytes(root, QStringLiteral("СтрелкаВправо")),
             QByteArray("ARROWZIP"));
    CHECK(writeFile(root,
                    QStringLiteral("CommonPictures/ДлительнаяОперация48/Ext/Picture.xml"),
                    QByteArray("<ExtPicture><Picture><xr:Abs>Picture.gif</xr:Abs>"
                               "</Picture></ExtPicture>")));
    CHECK(writeFile(root,
                    QStringLiteral("CommonPictures/ДлительнаяОперация48/Ext/Picture/"
                                   "Picture.gif"),
                    QByteArray("GIF89a")));
    CHECK_EQ(v8::formui::dumpPictureBytes(root, QStringLiteral("ДлительнаяОперация48")),
             QByteArray("GIF89a"));

    // Пустой корень — форма открыта вне выгрузки, искать негде.
    CHECK(v8::formui::dumpPictureBytes(QString(), QStringLiteral("Отчеты")).isEmpty());
}
