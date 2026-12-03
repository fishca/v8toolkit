#include "v8/form/form_xml_writer.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <sstream>
#include <vector>

#include "v8/base/string_utils.h"
#include "v8/xml/document.h"

namespace v8::form {
namespace {

using v8::xml::Node;
using v8::xml::NodeKind;

std::u16string numberText(int value) {
    const std::string text = std::to_string(value);
    return std::u16string(text.begin(), text.end());
}

/// Служебные контейнеры, внутри которых лежат реквизиты, команды и события, а
/// не элементы интерфейса.  Их `id`/`name` не должны перехватывать выбор.
bool isServiceContainer(const std::u16string& local) {
    return local == u"Attributes" || local == u"Commands" ||
           local == u"Events" || local == u"Settings" ||
           local == u"ContextMenu" || local == u"ExtendedTooltip" ||
           local == u"Columns";
}

Node* findItem(Node* node, const FormItemEdit& edit, bool byName) {
    if (node == nullptr || node->kind() != NodeKind::Element) {
        return nullptr;
    }
    const std::u16string local = node->localName();
    if (node->name() != u"Form" && !isServiceContainer(local)) {
        if (byName) {
            if (!edit.name.empty() && node->attributeValue(u"name") == edit.name) {
                return node;
            }
        } else if (!edit.id.empty() && node->attributeValue(u"id") == edit.id) {
            return node;
        }
    }
    for (const auto& child : node->children()) {
        if (child->kind() != NodeKind::Element ||
            isServiceContainer(child->localName())) {
            continue;
        }
        if (Node* found = findItem(child.get(), edit, byName)) {
            return found;
        }
    }
    return nullptr;
}

Node* findById(Node* node, std::u16string_view id) {
    if (node == nullptr || node->kind() != NodeKind::Element ||
        id.empty()) {
        return nullptr;
    }
    if (node->name() != u"Form" && !isServiceContainer(node->localName()) &&
        node->attributeValue(u"id") == id) {
        return node;
    }
    for (const auto& child : node->children()) {
        if (child->kind() != NodeKind::Element ||
            isServiceContainer(child->localName())) {
            continue;
        }
        if (Node* found = findById(child.get(), id)) {
            return found;
        }
    }
    return nullptr;
}

Node* findByName(Node* node, std::u16string_view name) {
    if (node == nullptr || node->kind() != NodeKind::Element ||
        name.empty()) {
        return nullptr;
    }
    if (node->name() != u"Form" && !isServiceContainer(node->localName()) &&
        node->attributeValue(u"name") == name) {
        return node;
    }
    for (const auto& child : node->children()) {
        if (child->kind() != NodeKind::Element ||
            isServiceContainer(child->localName())) {
            continue;
        }
        if (Node* found = findByName(child.get(), name)) {
            return found;
        }
    }
    return nullptr;
}

std::size_t childIndex(const Node& parent, const Node* child) {
    for (std::size_t index = 0; index < parent.children().size(); ++index) {
        if (parent.children()[index].get() == child) {
            return index;
        }
    }
    return parent.children().size();
}

Node* insertValueAfter(Node& parent, const std::u16string& name,
                       const std::u16string& value, Node* after) {
    if (Node* existing = parent.childLocal(name)) {
        existing->setTextContent(value);
        return existing;
    }
    const std::size_t index = after != nullptr ? childIndex(parent, after) + 1 : 0;
    Node& element = parent.insertElement(index, name);
    element.appendText(value);
    return &element;
}

void removeIfPresent(Node& parent, const std::u16string& name) {
    if (Node* existing = parent.childLocal(name)) {
        parent.removeChild(existing);
    }
}

Node& appendTitle(Node& item, const std::u16string& value) {
    Node& titleElement = item.appendElement(u"Title");
    Node& localized = titleElement.appendElement(u"v8:item");
    localized.appendElement(u"v8:lang").appendText(u"ru");
    localized.appendElement(u"v8:content").appendText(value);
    return titleElement;
}

void writeTitle(Node& item, const std::u16string& value) {
    Node* title = item.childLocal(u"Title");
    if (value.empty()) {
        if (title != nullptr) {
            item.removeChild(title);
        }
        return;
    }

    if (title == nullptr) {
        // В InputField платформа пишет Title после DataPath; для групп Title
        // стоит первым.  New-узел вставляем после DataPath, если он есть.
        Node* dataPath = item.childLocal(u"DataPath");
        const std::size_t index = dataPath != nullptr
                                      ? childIndex(item, dataPath) + 1
                                      : 0;
        auto titleNode = std::make_unique<Node>(NodeKind::Element);
        titleNode->setName(u"Title");
        Node& inserted = *item.insertChild(index, std::move(titleNode));
        // appendTitle добавляет сам элемент Title; здесь он уже создан, иначе
        // получался <Title><Title>…</Title></Title>, невалидный для XDTO.
        Node& localized = inserted.appendElement(u"v8:item");
        localized.appendElement(u"v8:lang").appendText(u"ru");
        localized.appendElement(u"v8:content").appendText(value);
        return;
    }

    Node* target = nullptr;
    Node* firstItem = nullptr;
    for (const auto& child : title->children()) {
        if (child->kind() != NodeKind::Element ||
            child->localName() != u"item") {
            continue;
        }
        if (firstItem == nullptr) {
            firstItem = child.get();
        }
        if (child->childValue(u"v8:lang") == u"ru" ||
            child->childValue(u"lang") == u"ru") {
            target = child.get();
            break;
        }
    }
    if (target == nullptr) {
        target = firstItem;
    }
    if (target == nullptr) {
        appendTitle(*title, value);
        return;
    }
    if (Node* content = target->childLocal(u"content")) {
        content->setTextContent(value);
    } else {
        target->appendElement(u"v8:content").appendText(value);
    }
}

bool readDocument(const std::filesystem::path& path,
                  v8::xml::XmlDocument* document, FormSaveResult* out) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        out->error = "не удалось открыть Form.xml";
        return false;
    }
    const std::string bytes((std::istreambuf_iterator<char>(input)),
                            std::istreambuf_iterator<char>());
    input.close();
    auto parsed = v8::xml::XmlDocument::parseUtf8(bytes);
    if (!parsed.has_value()) {
        out->error = "Form.xml не разобран как XML";
        return false;
    }
    *document = std::move(*parsed);
    return true;
}

bool saveDocument(const std::filesystem::path& path,
                  v8::xml::XmlDocument& document, FormSaveResult* out) {
    const std::string outputBytes = document.serializeUtf8();

    // Резервная копия: правка XML должна быть обратимой без git.
    const auto now = std::chrono::system_clock::now();
    const std::time_t time = std::chrono::system_clock::to_time_t(now);
    std::tm localTime{};
#if defined(_WIN32)
    localtime_s(&localTime, &time);
#else
    localtime_r(&time, &localTime);
#endif
    std::ostringstream suffix;
    suffix << ".bak-" << std::put_time(&localTime, "%Y%m%d-%H%M%S");
    std::filesystem::path backup = path;
    backup += suffix.str();
    std::error_code copyError;
    std::filesystem::copy_file(path, backup,
                               std::filesystem::copy_options::overwrite_existing,
                               copyError);
    if (copyError) {
        out->error = "не удалось создать резервную копию: " + copyError.message();
        return false;
    }

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        out->error = "не удалось открыть Form.xml для записи";
        return false;
    }
    file.write(outputBytes.data(), static_cast<std::streamsize>(outputBytes.size()));
    file.flush();
    if (!file) {
        out->error = "ошибка записи Form.xml";
        return false;
    }

    const std::u8string backupUtf8 = backup.u8string();
    out->backup.assign(reinterpret_cast<const char*>(backupUtf8.data()),
                       backupUtf8.size());
    out->ok = true;
    return true;
}

int maxNumericId(Node* node) {
    if (node == nullptr) {
        return 0;
    }
    int maximum = 0;
    if (node->kind() == NodeKind::Element) {
        const std::u16string value = node->attributeValue(u"id");
        try {
            if (!value.empty()) {
                const int parsed = std::stoi(v8::base::toUtf8(value));
                maximum = std::max(maximum, parsed);
            }
        } catch (...) {
        }
    }
    for (const auto& child : node->children()) {
        maximum = std::max(maximum, maxNumericId(child.get()));
    }
    return maximum;
}

} // namespace

bool saveFormItemProperties(const std::filesystem::path& path,
                            const FormItemEdit& edit,
                            FormSaveResult* result) {
    FormSaveResult local;
    FormSaveResult* out = result != nullptr ? result : &local;
    *out = FormSaveResult();

    v8::xml::XmlDocument document;
    if (!readDocument(path, &document, out)) {
        return false;
    }
    Node* root = document.documentElement();
    if (root == nullptr) {
        out->error = "в Form.xml нет корневого элемента";
        return false;
    }
    Node* item = findItem(root, edit, false);
    if (item == nullptr) {
        item = findItem(root, edit, true);
    }
    if (item == nullptr) {
        out->error = "элемент формы не найден";
        return false;
    }

    if (edit.updateTitle) {
        writeTitle(*item, edit.title);
    }

    if (edit.updateVisible) {
        if (edit.visible) {
            removeIfPresent(*item, u"Visible");
        } else if (Node* visible = item->childLocal(u"Visible")) {
            visible->setTextContent(u"false");
        } else {
            Node* anchor = item->childLocal(u"DataPath");
            if (anchor == nullptr) {
                anchor = item->childLocal(u"Title");
            }
            insertValueAfter(*item, u"Visible", u"false", anchor);
        }
    }

    if (edit.updateWidth) {
        if (edit.width > 0) {
            insertValueAfter(*item, u"Width", numberText(edit.width),
                             item->childLocal(u"Title"));
        } else {
            removeIfPresent(*item, u"Width");
        }
    }
    if (edit.updateHeight) {
        if (edit.height > 0) {
            Node* anchor = item->childLocal(u"Width");
            if (anchor == nullptr) {
                anchor = item->childLocal(u"Title");
            }
            insertValueAfter(*item, u"Height", numberText(edit.height), anchor);
        } else {
            removeIfPresent(*item, u"Height");
        }
    }

    return saveDocument(path, document, out);
}

bool addInputField(const std::filesystem::path& path,
                   const FormItemCreate& edit,
                   FormSaveResult* result) {
    FormSaveResult local;
    FormSaveResult* out = result != nullptr ? result : &local;
    *out = FormSaveResult();

    if (edit.name.empty()) {
        out->error = "не задано имя поля";
        return false;
    }
    v8::xml::XmlDocument document;
    if (!readDocument(path, &document, out)) {
        return false;
    }
    Node* root = document.documentElement();
    Node* parent = findById(root, edit.parentId);
    if (parent == nullptr) {
        out->error = "родительская группа не найдена";
        return false;
    }
    if (findByName(root, edit.name) != nullptr) {
        out->error = "элемент с таким именем уже есть";
        return false;
    }
    Node* childItems = parent->childLocal(u"ChildItems");
    if (childItems == nullptr) {
        childItems = &parent->appendElement(u"ChildItems");
    }

    const int id = maxNumericId(root) + 1;
    Node& field = childItems->appendElement(u"InputField");
    field.setAttribute(u"name", edit.name);
    field.setAttribute(u"id", numberText(id));
    field.appendElement(u"DataPath").appendText(edit.dataPath);
    if (!edit.title.empty()) {
        appendTitle(field, edit.title);
    }

    return saveDocument(path, document, out);
}

bool addUsualGroup(const std::filesystem::path& path,
                   const FormGroupCreate& edit,
                   FormSaveResult* result) {
    FormSaveResult local;
    FormSaveResult* out = result != nullptr ? result : &local;
    *out = FormSaveResult();

    if (edit.name.empty()) {
        out->error = "не задано имя группы";
        return false;
    }
    v8::xml::XmlDocument document;
    if (!readDocument(path, &document, out)) {
        return false;
    }
    Node* root = document.documentElement();
    Node* parent = findById(root, edit.parentId);
    if (parent == nullptr) {
        out->error = "родительская группа не найдена";
        return false;
    }
    if (findByName(root, edit.name) != nullptr) {
        out->error = "элемент с таким именем уже есть";
        return false;
    }
    Node* childItems = parent->childLocal(u"ChildItems");
    if (childItems == nullptr) {
        childItems = &parent->appendElement(u"ChildItems");
    }

    const int id = maxNumericId(root) + 1;
    Node& group = childItems->appendElement(u"UsualGroup");
    group.setAttribute(u"name", edit.name);
    group.setAttribute(u"id", numberText(id));
    if (!edit.title.empty()) {
        appendTitle(group, edit.title);
    }
    group.appendElement(u"Group").appendText(edit.horizontal ? u"Horizontal"
                                                             : u"Vertical");
    group.appendElement(u"ChildItems");

    return saveDocument(path, document, out);
}

bool addUsualButton(const std::filesystem::path& path,
                    const FormButtonCreate& edit,
                    FormSaveResult* result) {
    FormSaveResult local;
    FormSaveResult* out = result != nullptr ? result : &local;
    *out = FormSaveResult();

    if (edit.name.empty() || edit.commandName.empty()) {
        out->error = "не заданы имя или команда кнопки";
        return false;
    }
    v8::xml::XmlDocument document;
    if (!readDocument(path, &document, out)) {
        return false;
    }
    Node* root = document.documentElement();
    Node* parent = findById(root, edit.parentId);
    if (parent == nullptr) {
        out->error = "родительская группа не найдена";
        return false;
    }
    if (findByName(root, edit.name) != nullptr) {
        out->error = "элемент с таким именем уже есть";
        return false;
    }
    Node* childItems = parent->childLocal(u"ChildItems");
    if (childItems == nullptr) {
        childItems = &parent->appendElement(u"ChildItems");
    }

    const int id = maxNumericId(root) + 1;
    Node& button = childItems->appendElement(u"Button");
    button.setAttribute(u"name", edit.name);
    button.setAttribute(u"id", numberText(id));
    // В AutoCommandBar платформа ожидает CommandBarButton; UsualButton там
    // даёт форму, которую 1С не принимает при загрузке.
    const bool commandBar = edit.commandBarButton ||
                            parent->localName() == u"AutoCommandBar";
    button.appendElement(u"Type").appendText(
        commandBar ? u"CommandBarButton" : u"UsualButton");
    if (commandBar && edit.defaultButton) {
        button.appendElement(u"DefaultButton").appendText(u"true");
    }
    button.appendElement(u"CommandName").appendText(edit.commandName);
    if (!edit.title.empty()) {
        appendTitle(button, edit.title);
    }

    return saveDocument(path, document, out);
}

bool removeFormItem(const std::filesystem::path& path,
                    std::u16string_view id,
                    std::u16string_view name,
                    FormSaveResult* result) {
    FormSaveResult local;
    FormSaveResult* out = result != nullptr ? result : &local;
    *out = FormSaveResult();

    v8::xml::XmlDocument document;
    if (!readDocument(path, &document, out)) {
        return false;
    }
    Node* root = document.documentElement();
    Node* item = findById(root, id);
    if (item == nullptr) {
        item = findByName(root, name);
    }
    if (item == nullptr || item == root) {
        out->error = "элемент формы не найден";
        return false;
    }
    Node* parent = item->parent();
    if (parent == nullptr) {
        out->error = "у элемента нет родителя";
        return false;
    }
    parent->removeChild(item);
    return saveDocument(path, document, out);
}

bool moveFormItem(const std::filesystem::path& path,
                  std::u16string_view id,
                  std::u16string_view name,
                  int offset,
                  FormSaveResult* result) {
    FormSaveResult local;
    FormSaveResult* out = result != nullptr ? result : &local;
    *out = FormSaveResult();

    v8::xml::XmlDocument document;
    if (!readDocument(path, &document, out)) {
        return false;
    }
    Node* root = document.documentElement();
    Node* item = findById(root, id);
    if (item == nullptr) {
        item = findByName(root, name);
    }
    if (item == nullptr || item == root || item->parent() == nullptr) {
        out->error = "элемент формы не найден";
        return false;
    }
    if (!item->parent()->moveChild(item, offset)) {
        out->error = offset < 0 ? "элемент уже первый в группе"
                                : "элемент уже последний в группе";
        return false;
    }
    return saveDocument(path, document, out);
}

} // namespace v8::form
