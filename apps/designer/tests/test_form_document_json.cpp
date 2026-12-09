#include "test_framework.h"

#include "formdesign/form_document_json.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonObject>
#include <QUuid>

#include <utility>

using v8::form::FieldKind;
using v8::form::ItemType;
using v8::formdesign::Attribute;
using v8::formdesign::ButtonKind;
using v8::formdesign::FormDocument;
using v8::formdesign::makeElement;

namespace {

FormDocument sampleDocument() {
    FormDocument document;
    document.title = u"Карточка товара";
    document.attributes.push_back(Attribute{u"Наименование", u"Наименование", u"Строка(100)"});
    document.attributes.push_back(Attribute{u"Цена", u"Цена", u"Число(15,2)"});

    auto group = makeElement(ItemType::Group);
    group.name = u"Основные";
    group.title = u"Основные";
    const auto groupId = group.id;
    CHECK(document.insert({}, 0, std::move(group)));

    auto field = makeElement(ItemType::Field, FieldKind::Input);
    field.name = u"Наименование";
    field.title = u"Наименование";
    field.dataPath = u"Наименование";
    CHECK(document.insert(groupId, 0, std::move(field)));

    auto table = makeElement(ItemType::Table);
    table.name = u"Цены";
    table.title = u"Цены";
    const auto tableId = table.id;
    CHECK(document.insert({}, 1, std::move(table)));
    auto column = makeElement(ItemType::Column, FieldKind::Input);
    column.name = u"КолонкаЦена";
    column.title = u"Цена";
    CHECK(document.insert(tableId, 0, std::move(column)));

    auto button = makeElement(ItemType::Button, FieldKind::Input, ButtonKind::Primary);
    button.name = u"Записать";
    button.title = u"Записать";
    CHECK(document.insert({}, 2, std::move(button)));
    CHECK(document.validate());
    return document;
}

} // namespace

V8_TEST(formdesign_json_roundtrip) {
    const FormDocument source = sampleDocument();
    const QJsonObject object = v8::formdesign::documentToJson(source);

    FormDocument loaded;
    QString error;
    CHECK(v8::formdesign::documentFromJson(object, &loaded, &error));
    CHECK(error.isEmpty());
    CHECK_EQ(loaded.title, source.title);
    CHECK_EQ(loaded.attributes.size(), source.attributes.size());
    CHECK_EQ(loaded.items.size(), source.items.size());
    CHECK_EQ(loaded.items[0].name, std::u16string(u"Основные"));
    CHECK_EQ(loaded.items[0].children[0].id, source.items[0].children[0].id);
    CHECK_EQ(loaded.items[0].children[0].dataPath, std::u16string(u"Наименование"));
    CHECK_EQ(loaded.items[1].children.size(), std::size_t{1});
    CHECK_EQ(loaded.items[1].children[0].title, std::u16string(u"Цена"));
    CHECK_EQ(loaded.items[2].buttonKind, ButtonKind::Primary);
    CHECK(loaded.validate());
}

V8_TEST(formdesign_json_save_and_load) {
    const FormDocument source = sampleDocument();
    const QString directory =
        QDir::current().absoluteFilePath(QStringLiteral("v8toolkit-formdesign-test-") +
                                         QUuid::createUuid().toString(QUuid::WithoutBraces));
    CHECK(QDir().mkpath(directory));
    const QString path = directory + QStringLiteral("/product-card.v8form");

    QString error;
    CHECK(v8::formdesign::saveDocument(source, path, &error));
    CHECK(error.isEmpty());

    FormDocument loaded;
    CHECK(v8::formdesign::loadDocument(path, &loaded, &error));
    CHECK(error.isEmpty());
    if (loaded.items.size() != source.items.size() ||
        loaded.items.empty() || loaded.items[0].children.empty()) {
        CHECK(false);
        QDir(directory).removeRecursively();
        return;
    }
    CHECK_EQ(loaded.title, source.title);
    CHECK_EQ(loaded.items[0].children[0].name, source.items[0].children[0].name);
    QDir(directory).removeRecursively();
}

V8_TEST(formdesign_json_elements_roundtrip) {
    const FormDocument source = sampleDocument();
    const QJsonArray array = v8::formdesign::elementsToJson(source.items);
    CHECK_EQ(static_cast<std::size_t>(array.size()), source.items.size());

    std::vector<v8::formdesign::Element> loaded;
    QString error;
    CHECK(v8::formdesign::elementsFromJson(array, &loaded, &error));
    CHECK(error.isEmpty());
    CHECK_EQ(loaded.size(), source.items.size());
    CHECK_EQ(loaded[0].name, source.items[0].name);
    CHECK_EQ(loaded[0].children.size(), source.items[0].children.size());
    CHECK_EQ(loaded[0].children[0].dataPath, source.items[0].children[0].dataPath);
    CHECK_EQ(loaded[1].children[0].title, source.items[1].children[0].title);
    CHECK_EQ(loaded[2].buttonKind, ButtonKind::Primary);

    // Полезная нагрузка без идентификатора не должна молча превращаться в
    // элемент с пустым GUID: вставка такого элемента невозможна.
    QJsonObject broken = array[0].toObject();
    broken.remove(QStringLiteral("id"));
    std::vector<v8::formdesign::Element> rejected;
    CHECK(!v8::formdesign::elementsFromJson(QJsonArray{broken}, &rejected, &error));
    CHECK(!error.isEmpty());
}

V8_TEST(formdesign_json_rejects_wrong_format_and_version) {
    FormDocument source;
    source.title = u"Тест";
    QJsonObject object = v8::formdesign::documentToJson(source);

    object.insert(QStringLiteral("format"), QStringLiteral("something-else"));
    FormDocument loaded;
    QString error;
    CHECK(!v8::formdesign::documentFromJson(object, &loaded, &error));
    CHECK(!error.isEmpty());

    object = v8::formdesign::documentToJson(source);
    object.insert(QStringLiteral("version"), 99);
    CHECK(!v8::formdesign::documentFromJson(object, &loaded, &error));
    CHECK(error.contains(QStringLiteral("99")));
}

V8_TEST(formdesign_json_rejects_invalid_structure) {
    FormDocument source = sampleDocument();
    QJsonObject object = v8::formdesign::documentToJson(source);
    QJsonArray items = object.value(QStringLiteral("items")).toArray();
    QJsonObject group = items[0].toObject();
    QJsonArray children = group.value(QStringLiteral("children")).toArray();
    QJsonObject field = children[0].toObject();
    field.insert(QStringLiteral("dataPath"), QStringLiteral("НетТакого"));
    children[0] = field;
    group.insert(QStringLiteral("children"), children);
    items[0] = group;
    object.insert(QStringLiteral("items"), items);

    FormDocument loaded;
    QString error;
    CHECK(!v8::formdesign::documentFromJson(object, &loaded, &error));
    CHECK(error.contains(QStringLiteral("НетТакого")));
}
