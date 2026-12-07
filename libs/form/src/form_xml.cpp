#include "v8/form/form.h"

#include "v8/base/string_utils.h"
#include "v8/xml/document.h"
#include "v8/xml/node.h"

#include <algorithm>
#include <functional>
#include <optional>

namespace v8::form {

namespace {

using v8::xml::Node;

const Node* elementChild(const Node* parent, std::u16string_view localName) {
    if (parent == nullptr) {
        return nullptr;
    }
    for (const std::unique_ptr<Node>& child : parent->children()) {
        if (child->kind() == xml::NodeKind::Element && child->localName() == localName) {
            return child.get();
        }
    }
    return nullptr;
}

std::u16string elementText(const Node* parent, std::u16string_view localName) {
    const Node* child = elementChild(parent, localName);
    return child != nullptr ? child->textContent() : std::u16string();
}

/// Текст первого `<v8:content>` внутри локализованного значения.
std::u16string localized(const Node* node) {
    if (node == nullptr) {
        return {};
    }
    for (const std::unique_ptr<Node>& child : node->children()) {
        if (child->kind() != xml::NodeKind::Element) {
            continue;
        }
        if (child->localName() == u"content") {
            return child->textContent();
        }
        std::u16string nested = localized(child.get());
        if (!nested.empty()) {
            return nested;
        }
    }
    return {};
}

std::u16string titleOf(const Node* node) {
    return localized(elementChild(node, u"Title"));
}

bool boolOf(const Node* node, std::u16string_view name, bool fallback) {
    const Node* child = elementChild(node, name);
    if (child == nullptr) {
        return fallback;
    }
    const std::u16string text = child->textContent();
    return text == u"true" || text == u"1";
}

int intOf(const Node* node, std::u16string_view name, int fallback) {
    const Node* child = elementChild(node, name);
    if (child == nullptr) {
        return fallback;
    }
    const std::u16string text = child->textContent();
    if (text.empty()) {
        return fallback;
    }
    int value = 0;
    bool digits = false;
    for (const char16_t ch : text) {
        if (ch < u'0' || ch > u'9') {
            break;
        }
        value = value * 10 + static_cast<int>(ch - u'0');
        digits = true;
    }
    return digits ? value : fallback;
}

TitleLocation titleLocationOf(const Node* node) {
    const std::u16string value = elementText(node, u"TitleLocation");
    if (value == u"None") {
        return TitleLocation::None;
    }
    if (value == u"Top") {
        return TitleLocation::Top;
    }
    if (value == u"Left") {
        return TitleLocation::Left;
    }
    if (value == u"Right") {
        return TitleLocation::Right;
    }
    if (value == u"Bottom") {
        return TitleLocation::Bottom;
    }
    return TitleLocation::Auto;
}

GroupRepresentation representationOf(const Node* node) {
    const std::u16string value = elementText(node, u"Representation");
    if (value == u"Strong" || value == u"StrongSeparation") {
        return GroupRepresentation::Strong;
    }
    if (value == u"Weak" || value == u"WeakSeparation") {
        return GroupRepresentation::Weak;
    }
    if (value == u"Normal" || value == u"NormalSeparation") {
        return GroupRepresentation::Normal;
    }
    return GroupRepresentation::None;
}

std::u16string standardCommandTitle(std::u16string_view command) {
    if (command == u"Form.StandardCommand.WriteAndClose") {
        return u"Записать и закрыть";
    }
    if (command == u"Form.StandardCommand.Write") {
        return u"Записать";
    }
    if (command == u"Form.StandardCommand.Undo") {
        return u"Отменить";
    }
    if (command == u"Form.StandardCommand.Redo") {
        return u"Повторить";
    }
    if (command == u"Form.StandardCommand.Create") {
        return u"Создать";
    }
    if (command == u"Form.StandardCommand.Copy") {
        return u"Скопировать";
    }
    if (command == u"Form.StandardCommand.Delete") {
        return u"Удалить";
    }
    if (command == u"Form.StandardCommand.CustomizeForm" ||
        command == u"CustomizeForm") {
        return u"Изменить форму";
    }
    if (command == u"Form.StandardCommand.Help" || command == u"Help") {
        return u"Справка";
    }
    if (command == u"Form.StandardCommand.Print" || command == u"Print") {
        return u"Печать";
    }
    if (command == u"Form.StandardCommand.CreateBasedOn" ||
        command == u"CreateBasedOn") {
        return u"Создать на основании";
    }
    if (command == u"Form.StandardCommand.GoTo" || command == u"GoTo") {
        return u"Перейти";
    }
    if (command == u"Form.StandardCommand.Close" || command == u"Close") {
        return u"Закрыть";
    }
    if (command == u"Form.StandardCommand.Refresh" || command == u"Refresh") {
        return u"Обновить";
    }
    return {};
}

/// Подпись кнопки: собственный заголовок, затем словарь стандартных команд,
/// затем последний сегмент имени команды (ОК, Отмена, …).
std::u16string buttonTitle(const Node* node, const std::u16string& command) {
    std::u16string title = titleOf(node);
    if (!title.empty()) {
        return title;
    }
    title = standardCommandTitle(command);
    if (!title.empty()) {
        return title;
    }
    const std::size_t dot = command.find_last_of(u'.');
    if (dot != std::u16string::npos && dot + 1 < command.size()) {
        return command.substr(dot + 1);
    }
    return {};
}

void parseItems(const Node* container, std::vector<Item>* out);

Item parseItem(const Node* node);

void parseChildItems(const Node* node, std::vector<Item>* out) {
    parseItems(elementChild(node, u"ChildItems"), out);
}

void parseItems(const Node* container, std::vector<Item>* out) {
    if (container == nullptr) {
        return;
    }
    for (const std::unique_ptr<Node>& child : container->children()) {
        if (child->kind() != xml::NodeKind::Element) {
            continue;
        }
        const std::u16string local = child->localName();
        if (local == u"ChildItems") {
            parseItems(child.get(), out);
            continue;
        }
        if (local == u"ContextMenu" || local == u"ExtendedTooltip" ||
            local == u"SearchStringAddition" || local == u"ViewStatusAddition" ||
            local == u"SearchControlAddition" || local == u"Events") {
            continue;
        }
        Item item = parseItem(child.get());
        if (item.type != ItemType::Other) {
            out->push_back(std::move(item));
        }
    }
}

Item parseItem(const Node* node) {
    const std::u16string local = node->localName();
    Item item;
    item.name = node->attributeValue(u"name");
    item.id = node->attributeValue(u"id");
    item.title = titleOf(node);
    item.tooltip = localized(elementChild(node, u"ToolTip"));
    item.dataPath = elementText(node, u"DataPath");
    item.commandName = elementText(node, u"CommandName");
    item.buttonRepresentation = elementText(node, u"Representation");
    item.commandBarButton = elementText(node, u"Type") == u"CommandBarButton";
    item.visible = boolOf(node, u"Visible", true);
    item.enabled = boolOf(node, u"Enabled", true);
    item.readOnly = boolOf(node, u"ReadOnly", false);
    item.multiLine = boolOf(node, u"MultiLine", false);
    item.showTitle = boolOf(node, u"ShowTitle", true);
    item.collapsed = boolOf(node, u"Collapsed", false);
    item.titleLocation = titleLocationOf(node);
    item.widthUnits = intOf(node, u"Width", -1);
    item.heightUnits = intOf(node, u"Height", -1);
    // Платформа пишет `AutoMaxWidth=false` только вместе с `MaxWidth`: это
    // фиксированная максимальная ширина поля (у полей без `Width` она и есть
    // отображаемая ширина — так выглядят «Номер» и «Дата» документа 1С).
    if (elementChild(node, u"MaxWidth") != nullptr) {
        item.hasMaxWidth = true;
        item.maxWidthUnits = intOf(node, u"MaxWidth", -1);
    }
    if (const Node* autoMaxWidth = elementChild(node, u"AutoMaxWidth")) {
        item.hasAutoMaxWidth = true;
        item.autoMaxWidth = autoMaxWidth->textContent() == u"true" ||
                            autoMaxWidth->textContent() == u"1";
    }
    if (const Node* stretch = elementChild(node, u"HorizontalStretch")) {
        item.hasHorizontalStretch = true;
        item.horizontalStretch = stretch->textContent() == u"true" ||
                                 stretch->textContent() == u"1";
    }
    if (const Node* stretch = elementChild(node, u"VerticalStretch")) {
        item.hasVerticalStretch = true;
        item.verticalStretch = stretch->textContent() == u"true" ||
                               stretch->textContent() == u"1";
    }
    item.columnsCount = intOf(node, u"ColumnsCount", intOf(node, u"ColumnCount", 0));
    if (const Node* picture = elementChild(node, u"Picture")) {
        item.picture = picture->textContent();
        if (const Node* ref = elementChild(picture, u"Ref")) {
            item.picture = ref->textContent();
        }
    }
    if (local == u"Button") {
        item.type = ItemType::Button;
        item.defaultButton = boolOf(node, u"DefaultButton", false);
        item.title = buttonTitle(node, item.commandName);
        return item;
    }
    if (local == u"UsualGroup") {
        item.type = ItemType::Group;
        item.groupKind = 5;
        const std::u16string group = elementText(node, u"Group");
        item.orientation = group == u"Horizontal" ? 1 : 0;
        item.groupMode = item.orientation;
        item.representation = representationOf(node);
        item.behavior = elementText(node, u"Behavior") == u"Collapsible" ? GroupBehavior::Collapsible
                                                                        : GroupBehavior::Usual;
        item.hasBehavior = true;
        parseChildItems(node, &item.children);
        return item;
    }
    if (local == u"Pages") {
        item.type = ItemType::Group;
        item.groupKind = 3;
        const std::u16string representation = elementText(node, u"PagesRepresentation");
        item.pagesAsTabs = representation != u"None";
        parseChildItems(node, &item.children);
        return item;
    }
    if (local == u"Page") {
        item.type = ItemType::Group;
        item.groupKind = 4;
        item.orientation = 0;
        parseChildItems(node, &item.children);
        return item;
    }
    if (local == u"AutoCommandBar") {
        // Именно AutoCommandBar, а не просто Group: от этого зависит
        // отрисовка верхней панели текстом, а вложенных CommandBar — иконками.
        item.type = ItemType::AutoCommandBar;
        item.groupKind = 9;
        item.orientation = 1;
        parseChildItems(node, &item.children);
        return item;
    }
    if (local == u"CommandBar") {
        item.type = ItemType::Group;
        item.groupKind = 9;
        item.orientation = 1;
        parseChildItems(node, &item.children);
        return item;
    }
    if (local == u"ButtonGroup") {
        item.type = ItemType::Group;
        item.groupKind = 6;
        item.orientation = 1;
        parseChildItems(node, &item.children);
        return item;
    }
    if (local == u"Popup") {
        item.type = ItemType::Button;
        item.popup = true;
        item.title = titleOf(node);
        if (item.title.empty()) {
            item.title = item.name;
        }
        return item;
    }
    if (local == u"Table") {
        item.type = ItemType::Table;
        parseChildItems(node, &item.children);
        return item;
    }
    if (local == u"ColumnGroup") {
        item.type = ItemType::Group;
        item.groupKind = 8;
        item.orientation = 0;
        parseChildItems(node, &item.children);
        return item;
    }
    if (local == u"InputField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::Input;
        item.fieldKindCode = 2;
        return item;
    }
    if (local == u"LabelField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::Label;
        item.fieldKindCode = 1;
        return item;
    }
    if (local == u"CheckBoxField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::CheckBox;
        item.fieldKindCode = 3;
        return item;
    }
    if (local == u"RadioButtonField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::RadioButton;
        item.fieldKindCode = 5;
        const Node* list = elementChild(node, u"ChoiceList");
        if (list != nullptr) {
            for (const std::unique_ptr<Node>& choice : list->children()) {
                if (choice->kind() != xml::NodeKind::Element) {
                    continue;
                }
                // Платформа хранит подпись варианта внутри
                // `xr:Value/FormChoiceListDesTimeValue/Presentation`, а не
                // прямо в `xr:Item`: у элемента списка стоит пустой
                // `<xr:Presentation/>`.  Без этого переключатели показывали
                // синоним реквизита вместо своих вариантов.
                const Node* value = elementChild(choice.get(), u"Value");
                const Node* presentation =
                    value != nullptr ? elementChild(value, u"Presentation") : nullptr;
                if (presentation == nullptr) {
                    presentation = elementChild(choice.get(), u"Presentation");
                }
                std::u16string text = localized(presentation);
                if (text.empty()) {
                    text = choice->attributeValue(u"Presentation");
                }
                if (!text.empty()) {
                    item.choiceItems.push_back(std::move(text));
                }
            }
        }
        return item;
    }
    if (local == u"CalendarField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::Calendar;
        item.fieldKindCode = 8;
        return item;
    }
    if (local == u"SpreadSheetDocumentField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::SpreadSheetDocument;
        item.fieldKindCode = 6;
        return item;
    }
    if (local == u"FormattedDocumentField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::FormattedDocument;
        item.fieldKindCode = 17;
        return item;
    }
    if (local == u"HTMLDocumentField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::HTMLDocument;
        item.fieldKindCode = 15;
        return item;
    }
    if (local == u"LabelDecoration" || local == u"PictureDecoration" ||
        local == u"Decoration") {
        item.type = ItemType::Decoration;
        return item;
    }
    return item;
}

Attribute parseXmlAttribute(const Node* node) {
    Attribute attribute;
    attribute.name = node->attributeValue(u"name");
    attribute.synonym = titleOf(node);
    const Node* type = elementChild(node, u"Type");
    if (type != nullptr) {
        for (const std::unique_ptr<Node>& typeChild : type->children()) {
            if (typeChild->kind() == xml::NodeKind::Element &&
                typeChild->localName() == u"Type") {
                attribute.typeHint = typeChild->textContent();
                break;
            }
        }
    }
    if (const Node* columns = elementChild(node, u"Columns")) {
        for (const std::unique_ptr<Node>& child : columns->children()) {
            if (child->kind() == xml::NodeKind::Element &&
                child->localName() == u"Column") {
                attribute.columns.push_back(parseXmlAttribute(child.get()));
            }
        }
    }
    return attribute;
}

std::u16string lastSegment(std::u16string_view text) {
    const std::size_t dot = text.find_last_of(u'.');
    return std::u16string(dot == std::u16string_view::npos ? text
                                                           : text.substr(dot + 1));
}

/// Заголовки колонок и кнопок: в XML подпись колонки лежит в реквизите-таблице,
/// а подпись кнопки — в описании команды, не в самом элементе.
void applyTitlesFromSchema(Form* form) {
    const auto fillTable = [form](Item* table) {
        if (table->dataPath.empty()) {
            return;
        }
        for (const Attribute& attribute : form->attributes) {
            if (!v8::base::equalsIgnoreCase(attribute.name, table->dataPath)) {
                continue;
            }
            for (Item& column : table->children) {
                if (!column.title.empty()) {
                    continue;
                }
                const std::u16string key = lastSegment(column.dataPath.empty()
                                                           ? column.name
                                                           : column.dataPath);
                for (const Attribute& schema : attribute.columns) {
                    if (v8::base::equalsIgnoreCase(schema.name, key) &&
                        !schema.synonym.empty()) {
                        column.title = schema.synonym;
                        break;
                    }
                }
            }
            return;
        }
    };
    const std::function<void(Item&)> visit = [&](Item& item) {
        if (item.type == ItemType::Table) {
            fillTable(&item);
        }
        if (item.type == ItemType::Button) {
            const std::u16string command = lastSegment(item.commandName);
            if (!command.empty()) {
                for (const Command& schema : form->commands) {
                    if (v8::base::equalsIgnoreCase(schema.name, command) &&
                        !schema.synonym.empty()) {
                        item.title = schema.synonym;
                        break;
                    }
                }
            }
        }
        if (item.type == ItemType::Group && (item.groupKind == 9 || item.groupKind == 6)) {
            for (Item& child : item.children) {
                if (child.type == ItemType::Button) {
                    const std::u16string command = lastSegment(child.commandName);
                    if (!command.empty()) {
                        for (const Command& schema : form->commands) {
                            if (v8::base::equalsIgnoreCase(schema.name, command) &&
                                !schema.synonym.empty()) {
                                child.title = schema.synonym;
                                break;
                            }
                        }
                    }
                }
            }
        }
        for (Item& child : item.children) {
            visit(child);
        }
    };
    for (Item& item : form->items) {
        visit(item);
    }
}

}  // namespace

bool parseFormXml(std::u16string_view xmlText, Form* form, std::u16string* error) {
    if (form == nullptr) {
        if (error != nullptr) {
            *error = u"Не передан результат разбора формы";
        }
        return false;
    }
    *form = Form{};
    const std::optional<xml::XmlDocument> document = xml::XmlDocument::parse(xmlText);
    if (!document.has_value()) {
        if (error != nullptr) {
            *error = u"XML формы не разобран";
        }
        return false;
    }
    const Node* root = document->documentElement();
    if (root == nullptr || root->localName() != u"Form") {
        if (error != nullptr) {
            *error = u"Корневой элемент не Form";
        }
        return false;
    }
    form->title = titleOf(root);

    // `<VerticalScroll>` — свойство самой формы; у групп и страниц своей
    // прокрутки в формате нет (см. docs/internal/1c-form-and-mxl.md).
    const std::u16string scroll = elementText(root, u"VerticalScroll");
    if (scroll == u"Auto") {
        form->verticalScroll = ScrollPolicy::Auto;
    } else if (scroll == u"AlwaysShow") {
        form->verticalScroll = ScrollPolicy::AlwaysShow;
    } else if (scroll == u"Never") {
        form->verticalScroll = ScrollPolicy::Never;
    }

    // Порядок важен: AutoCommandBar в XML стоит до ChildItems, и в превью он
    // должен остаться первой строкой.
    for (const std::unique_ptr<Node>& child : root->children()) {
        if (child->kind() != xml::NodeKind::Element) {
            continue;
        }
        const std::u16string local = child->localName();
        if (local == u"AutoCommandBar" || local == u"CommandBar") {
            Item item = parseItem(child.get());
            if (item.type != ItemType::Other) {
                form->items.push_back(std::move(item));
            }
        } else if (local == u"ChildItems") {
            parseItems(child.get(), &form->items);
        }
    }

    if (const Node* attributes = elementChild(root, u"Attributes")) {
        for (const std::unique_ptr<Node>& child : attributes->children()) {
            if (child->kind() != xml::NodeKind::Element ||
                child->localName() != u"Attribute") {
                continue;
            }
            form->attributes.push_back(parseXmlAttribute(child.get()));
        }
    }
    if (const Node* commands = elementChild(root, u"Commands")) {
        for (const std::unique_ptr<Node>& child : commands->children()) {
            if (child->kind() != xml::NodeKind::Element ||
                child->localName() != u"Command") {
                continue;
            }
            Command command;
            command.name = child->attributeValue(u"name");
            command.synonym = titleOf(child.get());
            form->commands.push_back(std::move(command));
        }
    }
    applyTitlesFromSchema(form);
    return true;
}

} // namespace v8::form
