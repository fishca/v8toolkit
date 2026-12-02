#include "v8/form/form_xml_writer.h"

#include <chrono>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iterator>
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
        if (child->kind() != NodeKind::Element) {
            continue;
        }
        if (isServiceContainer(child->localName())) {
            continue;
        }
        if (Node* found = findItem(child.get(), edit, byName)) {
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

void writeTitle(Node& item, const std::u16string& value) {
    Node* title = item.childLocal(u"Title");
    if (value.empty()) {
        if (title != nullptr) {
            item.removeChild(title);
        }
        return;
    }

    if (title == nullptr) {
        Node& titleElement = item.insertElement(0, u"Title");
        Node& localized = titleElement.appendElement(u"v8:item");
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
        Node& localized = title->appendElement(u"v8:item");
        localized.appendElement(u"v8:lang").appendText(u"ru");
        localized.appendElement(u"v8:content").appendText(value);
        return;
    }
    if (Node* content = target->childLocal(u"content")) {
        content->setTextContent(value);
    } else {
        target->appendElement(u"v8:content").appendText(value);
    }
}

} // namespace

bool saveFormItemProperties(const std::filesystem::path& path,
                            const FormItemEdit& edit,
                            FormSaveResult* result) {
    FormSaveResult local;
    FormSaveResult* out = result != nullptr ? result : &local;
    *out = FormSaveResult();

    std::ifstream input(path, std::ios::binary);
    if (!input) {
        out->error = "не удалось открыть Form.xml";
        return false;
    }
    std::string bytes((std::istreambuf_iterator<char>(input)),
                      std::istreambuf_iterator<char>());
    input.close();

    auto document = v8::xml::XmlDocument::parseUtf8(bytes);
    if (!document.has_value()) {
        out->error = "Form.xml не разобран как XML";
        return false;
    }

    Node* root = document->documentElement();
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
            Node* anchor = item->childLocal(u"Title");
            insertValueAfter(*item, u"Width", numberText(edit.width), anchor);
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

    // serialize() сам добавляет BOM, если он был в исходнике; повторно его
    // не подставляем, иначе в начале файла окажутся два BOM.
    const std::string outputBytes = document->serializeUtf8();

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

} // namespace v8::form
