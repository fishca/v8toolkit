#include "form_document_json.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSaveFile>

#include <algorithm>
#include <optional>
#include <utility>

namespace v8::formdesign {

namespace {

QString toQString(std::u16string_view text) {
    if (text.empty()) {
        return {};
    }
    return QString::fromUtf16(reinterpret_cast<const char16_t*>(text.data()),
                              static_cast<int>(text.size()));
}

std::u16string toStdU16(const QString& text) {
    const char16_t* data = reinterpret_cast<const char16_t*>(text.utf16());
    if (data == nullptr || text.isEmpty()) {
        return {};
    }
    return std::u16string(data, data + text.size());
}

bool fail(QString* error, const QString& text) {
    if (error != nullptr) {
        *error = text;
    }
    return false;
}

QString typeToString(v8::form::ItemType type) {
    switch (type) {
    case v8::form::ItemType::Group:
        return QStringLiteral("group");
    case v8::form::ItemType::Field:
        return QStringLiteral("field");
    case v8::form::ItemType::Button:
        return QStringLiteral("button");
    case v8::form::ItemType::Table:
        return QStringLiteral("table");
    case v8::form::ItemType::Decoration:
        return QStringLiteral("decoration");
    case v8::form::ItemType::Column:
        return QStringLiteral("column");
    case v8::form::ItemType::Other:
    case v8::form::ItemType::Search:
    case v8::form::ItemType::AutoCommandBar:
        break;
    }
    return {};
}

bool typeFromString(const QString& text, v8::form::ItemType* type) {
    if (text == QStringLiteral("group")) {
        *type = v8::form::ItemType::Group;
    } else if (text == QStringLiteral("field")) {
        *type = v8::form::ItemType::Field;
    } else if (text == QStringLiteral("button")) {
        *type = v8::form::ItemType::Button;
    } else if (text == QStringLiteral("table")) {
        *type = v8::form::ItemType::Table;
    } else if (text == QStringLiteral("decoration")) {
        *type = v8::form::ItemType::Decoration;
    } else if (text == QStringLiteral("column")) {
        *type = v8::form::ItemType::Column;
    } else {
        return false;
    }
    return true;
}

QString fieldKindToString(v8::form::FieldKind kind) {
    switch (kind) {
    case v8::form::FieldKind::Input:
        return QStringLiteral("input");
    case v8::form::FieldKind::CheckBox:
        return QStringLiteral("checkBox");
    case v8::form::FieldKind::RadioButton:
        return QStringLiteral("radio");
    case v8::form::FieldKind::Calendar:
        return QStringLiteral("date");
    case v8::form::FieldKind::Label:
        return QStringLiteral("label");
    case v8::form::FieldKind::Unknown:
    case v8::form::FieldKind::Picture:
    case v8::form::FieldKind::SpreadSheetDocument:
    case v8::form::FieldKind::TextDocument:
    case v8::form::FieldKind::ProgressBar:
    case v8::form::FieldKind::TrackBar:
    case v8::form::FieldKind::Chart:
    case v8::form::FieldKind::GraphicalSchema:
    case v8::form::FieldKind::HTMLDocument:
    case v8::form::FieldKind::FormattedDocument:
    case v8::form::FieldKind::Planner:
    case v8::form::FieldKind::PDFDocument:
        break;
    }
    return {};
}

bool fieldKindFromString(const QString& text, v8::form::FieldKind* kind) {
    if (text == QStringLiteral("input")) {
        *kind = v8::form::FieldKind::Input;
    } else if (text == QStringLiteral("checkBox")) {
        *kind = v8::form::FieldKind::CheckBox;
    } else if (text == QStringLiteral("radio")) {
        *kind = v8::form::FieldKind::RadioButton;
    } else if (text == QStringLiteral("date")) {
        *kind = v8::form::FieldKind::Calendar;
    } else if (text == QStringLiteral("label")) {
        *kind = v8::form::FieldKind::Label;
    } else {
        return false;
    }
    return true;
}

QString layoutToString(GroupLayout layout) {
    return layout == GroupLayout::Horizontal ? QStringLiteral("horizontal")
                                             : QStringLiteral("vertical");
}

GroupLayout layoutFromString(const QString& text) {
    return text == QStringLiteral("horizontal") ? GroupLayout::Horizontal
                                                : GroupLayout::Vertical;
}

QString buttonKindToString(ButtonKind kind) {
    switch (kind) {
    case ButtonKind::Normal:
        return QStringLiteral("normal");
    case ButtonKind::Primary:
        return QStringLiteral("primary");
    case ButtonKind::Flat:
        return QStringLiteral("flat");
    }
    return QStringLiteral("normal");
}

ButtonKind buttonKindFromString(const QString& text) {
    if (text == QStringLiteral("primary")) {
        return ButtonKind::Primary;
    }
    if (text == QStringLiteral("flat")) {
        return ButtonKind::Flat;
    }
    return ButtonKind::Normal;
}

QString representationToString(v8::form::GroupRepresentation representation) {
    switch (representation) {
    case v8::form::GroupRepresentation::None:
        return QStringLiteral("none");
    case v8::form::GroupRepresentation::Weak:
        return QStringLiteral("weak");
    case v8::form::GroupRepresentation::Normal:
        return QStringLiteral("normal");
    case v8::form::GroupRepresentation::Strong:
        return QStringLiteral("strong");
    }
    return QStringLiteral("weak");
}

v8::form::GroupRepresentation representationFromString(const QString& text) {
    if (text == QStringLiteral("none")) {
        return v8::form::GroupRepresentation::None;
    }
    if (text == QStringLiteral("normal")) {
        return v8::form::GroupRepresentation::Normal;
    }
    if (text == QStringLiteral("strong")) {
        return v8::form::GroupRepresentation::Strong;
    }
    return v8::form::GroupRepresentation::Weak;
}

QString titleLocationToString(v8::form::TitleLocation location) {
    switch (location) {
    case v8::form::TitleLocation::None:
        return QStringLiteral("none");
    case v8::form::TitleLocation::Auto:
        return QStringLiteral("auto");
    case v8::form::TitleLocation::Left:
        return QStringLiteral("left");
    case v8::form::TitleLocation::Top:
        return QStringLiteral("top");
    case v8::form::TitleLocation::Right:
        return QStringLiteral("right");
    case v8::form::TitleLocation::Bottom:
        return QStringLiteral("bottom");
    }
    return QStringLiteral("auto");
}

v8::form::TitleLocation titleLocationFromString(const QString& text) {
    if (text == QStringLiteral("none")) {
        return v8::form::TitleLocation::None;
    }
    if (text == QStringLiteral("left")) {
        return v8::form::TitleLocation::Left;
    }
    if (text == QStringLiteral("top")) {
        return v8::form::TitleLocation::Top;
    }
    if (text == QStringLiteral("right")) {
        return v8::form::TitleLocation::Right;
    }
    if (text == QStringLiteral("bottom")) {
        return v8::form::TitleLocation::Bottom;
    }
    return v8::form::TitleLocation::Auto;
}

QJsonObject elementToJson(const Element& element) {
    QJsonObject object;
    object.insert(QStringLiteral("id"), QString::fromStdString(element.id.toAsciiString()));
    object.insert(QStringLiteral("type"), typeToString(element.type));
    object.insert(QStringLiteral("name"), toQString(element.name));
    object.insert(QStringLiteral("title"), toQString(element.title));
    if (!element.tooltip.empty()) {
        object.insert(QStringLiteral("tooltip"), toQString(element.tooltip));
    }
    object.insert(QStringLiteral("visible"), element.visible);
    object.insert(QStringLiteral("showTitle"), element.showTitle);
    object.insert(QStringLiteral("titleLocation"),
                  titleLocationToString(element.titleLocation));

    if (element.type == v8::form::ItemType::Field ||
        element.type == v8::form::ItemType::Column) {
        object.insert(QStringLiteral("fieldKind"), fieldKindToString(element.fieldKind));
        if (!element.dataPath.empty()) {
            object.insert(QStringLiteral("dataPath"), toQString(element.dataPath));
        }
    }
    if (element.type == v8::form::ItemType::Button) {
        object.insert(QStringLiteral("buttonKind"), buttonKindToString(element.buttonKind));
    }
    if (element.type == v8::form::ItemType::Group) {
        object.insert(QStringLiteral("layout"), layoutToString(element.layout));
        object.insert(QStringLiteral("representation"),
                      representationToString(element.representation));
        object.insert(QStringLiteral("collapsible"), element.collapsible);
    }
    if (element.widthUnits >= 0) {
        object.insert(QStringLiteral("widthUnits"), element.widthUnits);
    }
    if (!element.choiceItems.empty()) {
        QJsonArray choices;
        for (const std::u16string& choice : element.choiceItems) {
            choices.append(toQString(choice));
        }
        object.insert(QStringLiteral("choiceItems"), choices);
    }
    if (!element.children.empty()) {
        QJsonArray children;
        for (const Element& child : element.children) {
            children.append(elementToJson(child));
        }
        object.insert(QStringLiteral("children"), children);
    }
    return object;
}

bool elementFromJson(const QJsonObject& object, Element* element, QString* error) {
    const QString typeText = object.value(QStringLiteral("type")).toString();
    if (!typeFromString(typeText, &element->type)) {
        return fail(error, QStringLiteral("Неизвестный вид элемента: %1").arg(typeText));
    }

    const QString idText = object.value(QStringLiteral("id")).toString();
    const std::optional<v8::base::Guid> id = v8::base::Guid::parse(idText.toStdString());
    if (!id.has_value()) {
        return fail(error, QStringLiteral("Некорректный идентификатор элемента: %1").arg(idText));
    }
    element->id = *id;
    element->name = toStdU16(object.value(QStringLiteral("name")).toString());
    element->title = toStdU16(object.value(QStringLiteral("title")).toString());
    element->tooltip = toStdU16(object.value(QStringLiteral("tooltip")).toString());
    element->visible = object.value(QStringLiteral("visible")).toBool(true);
    element->showTitle = object.value(QStringLiteral("showTitle")).toBool(true);
    element->titleLocation =
        titleLocationFromString(object.value(QStringLiteral("titleLocation")).toString());

    if (element->type == v8::form::ItemType::Field ||
        element->type == v8::form::ItemType::Column) {
        const QString fieldText = object.value(QStringLiteral("fieldKind")).toString();
        if (!fieldText.isEmpty() && !fieldKindFromString(fieldText, &element->fieldKind)) {
            return fail(error, QStringLiteral("Неизвестный вид поля: %1").arg(fieldText));
        }
        element->dataPath = toStdU16(object.value(QStringLiteral("dataPath")).toString());
    }
    if (element->type == v8::form::ItemType::Button) {
        element->buttonKind =
            buttonKindFromString(object.value(QStringLiteral("buttonKind")).toString());
    }
    if (element->type == v8::form::ItemType::Group) {
        element->layout = layoutFromString(object.value(QStringLiteral("layout")).toString());
        element->representation =
            representationFromString(object.value(QStringLiteral("representation")).toString());
        element->collapsible = object.value(QStringLiteral("collapsible")).toBool(false);
    }
    element->widthUnits = object.value(QStringLiteral("widthUnits")).toInt(-1);
    if (element->widthUnits < 0) {
        element->widthUnits = -1;
    }

    const QJsonArray choices = object.value(QStringLiteral("choiceItems")).toArray();
    for (const QJsonValue& choice : choices) {
        element->choiceItems.push_back(toStdU16(choice.toString()));
    }

    const QJsonArray children = object.value(QStringLiteral("children")).toArray();
    for (const QJsonValue& childValue : children) {
        if (!childValue.isObject()) {
            return fail(error, QStringLiteral("Дочерний элемент должен быть объектом."));
        }
        Element child;
        if (!elementFromJson(childValue.toObject(), &child, error)) {
            return false;
        }
        element->children.push_back(std::move(child));
    }
    return true;
}

} // namespace

QJsonObject documentToJson(const FormDocument& document) {
    QJsonObject object;
    object.insert(QStringLiteral("format"), QString::fromLatin1(kFormDocumentFormatName));
    object.insert(QStringLiteral("version"), kFormDocumentFormatVersion);
    object.insert(QStringLiteral("title"), toQString(document.title));

    QJsonArray attributes;
    for (const Attribute& attribute : document.attributes) {
        QJsonObject item;
        item.insert(QStringLiteral("name"), toQString(attribute.name));
        item.insert(QStringLiteral("synonym"), toQString(attribute.synonym));
        item.insert(QStringLiteral("type"), toQString(attribute.typeHint));
        attributes.append(item);
    }
    object.insert(QStringLiteral("attributes"), attributes);

    QJsonArray items;
    for (const Element& element : document.items) {
        items.append(elementToJson(element));
    }
    object.insert(QStringLiteral("items"), items);
    return object;
}

QJsonArray elementsToJson(const std::vector<Element>& elements) {
    QJsonArray array;
    for (const Element& element : elements) {
        array.append(elementToJson(element));
    }
    return array;
}

bool elementsFromJson(const QJsonArray& array, std::vector<Element>* elements, QString* error) {
    if (elements == nullptr) {
        return fail(error, QStringLiteral("Не передан приёмник элементов."));
    }
    std::vector<Element> parsed;
    parsed.reserve(static_cast<std::size_t>(array.size()));
    for (const QJsonValue& value : array) {
        if (!value.isObject()) {
            return fail(error, QStringLiteral("Элемент формы должен быть объектом."));
        }
        Element element;
        if (!elementFromJson(value.toObject(), &element, error)) {
            return false;
        }
        parsed.push_back(std::move(element));
    }
    *elements = std::move(parsed);
    return true;
}

bool documentFromJson(const QJsonObject& object, FormDocument* document, QString* error) {
    if (document == nullptr) {
        return false;
    }
    const QString format = object.value(QStringLiteral("format")).toString();
    if (format != QString::fromLatin1(kFormDocumentFormatName)) {
        return fail(error, QStringLiteral("Это не форма v8toolkit: поле format равно «%1».")
                               .arg(format));
    }
    const QJsonValue versionValue = object.value(QStringLiteral("version"));
    if (!versionValue.isDouble()) {
        return fail(error, QStringLiteral("В файле не указана версия формата."));
    }
    const int version = versionValue.toInt();
    if (version != kFormDocumentFormatVersion) {
        return fail(error, QStringLiteral("Версия формата %1 не поддерживается (ожидается %2).")
                               .arg(version)
                               .arg(kFormDocumentFormatVersion));
    }

    FormDocument parsed;
    parsed.title = toStdU16(object.value(QStringLiteral("title")).toString());
    if (parsed.title.empty()) {
        parsed.title = u"Новая форма";
    }

    const QJsonArray attributes = object.value(QStringLiteral("attributes")).toArray();
    for (const QJsonValue& value : attributes) {
        if (!value.isObject()) {
            return fail(error, QStringLiteral("Реквизит формы должен быть объектом."));
        }
        const QJsonObject item = value.toObject();
        Attribute attribute;
        attribute.name = toStdU16(item.value(QStringLiteral("name")).toString());
        attribute.synonym = toStdU16(item.value(QStringLiteral("synonym")).toString());
        attribute.typeHint = toStdU16(item.value(QStringLiteral("type")).toString());
        parsed.attributes.push_back(std::move(attribute));
    }

    const QJsonArray items = object.value(QStringLiteral("items")).toArray();
    for (const QJsonValue& value : items) {
        if (!value.isObject()) {
            return fail(error, QStringLiteral("Элемент формы должен быть объектом."));
        }
        Element element;
        if (!elementFromJson(value.toObject(), &element, error)) {
            return false;
        }
        parsed.items.push_back(std::move(element));
    }

    parsed.normalizeNames();
    std::u16string validationError;
    if (!parsed.validate(&validationError)) {
        return fail(error, QStringLiteral("Форма не прошла проверку: %1")
                               .arg(toQString(validationError)));
    }
    *document = std::move(parsed);
    return true;
}

bool saveDocument(const FormDocument& document, const QString& path, QString* error) {
    std::u16string validationError;
    if (!document.validate(&validationError)) {
        return fail(error, QStringLiteral("Форма не прошла проверку: %1")
                               .arg(toQString(validationError)));
    }

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(error, QStringLiteral("Не удалось открыть %1 для записи: %2")
                               .arg(QFileInfo(path).fileName(), file.errorString()));
    }
    const QByteArray bytes = QJsonDocument(documentToJson(document)).toJson(QJsonDocument::Indented);
    if (file.write(bytes) != bytes.size()) {
        return fail(error, QStringLiteral("Не удалось записать %1: %2")
                               .arg(QFileInfo(path).fileName(), file.errorString()));
    }
    if (!file.commit()) {
        return fail(error, QStringLiteral("Не удалось сохранить %1: %2")
                               .arg(QFileInfo(path).fileName(), file.errorString()));
    }
    return true;
}

bool loadDocument(const QString& path, FormDocument* document, QString* error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(error, QStringLiteral("Не удалось открыть %1: %2")
                               .arg(QFileInfo(path).fileName(), file.errorString()));
    }
    QJsonParseError parseError;
    const QJsonDocument json = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return fail(error, QStringLiteral("Ошибка JSON в %1, позиция %2: %3")
                               .arg(QFileInfo(path).fileName())
                               .arg(parseError.offset)
                               .arg(parseError.errorString()));
    }
    if (!json.isObject()) {
        return fail(error, QStringLiteral("Корень %1 должен быть JSON-объектом.")
                               .arg(QFileInfo(path).fileName()));
    }
    return documentFromJson(json.object(), document, error);
}

} // namespace v8::formdesign
