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
#include "v8/metadata/form_events.h"
#include "v8/xml/document.h"

namespace v8::form {
namespace {

using v8::xml::Node;
using v8::xml::NodeKind;

std::u16string numberText(int value) {
    const std::string text = std::to_string(value);
    return std::u16string(text.begin(), text.end());
}

/// Кегль шрифта для атрибута `height`: `FontSpec` хранит десятые пункта, а
/// платформа пишет пункты и допускает дробное (`9.8`).  Запись «130» вместо
/// «13» втрое увеличивала шрифт при перечитывании (ADR-0232).
std::u16string fontHeightText(int tenths) {
    if (tenths <= 0) {
        return numberText(tenths);
    }
    std::u16string text = numberText(tenths / 10);
    const int frac = tenths % 10;
    if (frac != 0) {
        text += u'.';
        text += static_cast<char16_t>(u'0' + frac);
    }
    return text;
}

/// Ссылка на платформенный шрифт интерфейса: `<Font ref="sys:DefaultGUIFont"
/// kind="WindowsFont"/>`.  В корпусе 4849 форм выгрузки других `sys:`-шрифтов
/// нет; такой шрифт пишется видом `WindowsFont`, а не `StyleItem` (ADR-0233).
bool isPlatformFontRef(const std::u16string& reference) {
    return reference.starts_with(u"sys:");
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

Node& insertElementAfter(Node& parent, const std::u16string& name, Node* after) {
    const std::size_t index = after != nullptr ? childIndex(parent, after) + 1 : 0;
    return parent.insertElement(index, name);
}

void removeIfPresent(Node& parent, const std::u16string& name) {
    Node* existing = parent.childLocal(name);
    if (existing == nullptr) {
        return;
    }
    // Вместе с тегом убираем отступ перед ним: иначе в выгрузке остаётся
    // пустая строка, потому что перенос строки хранится текстовым узлом.
    const std::size_t index = childIndex(parent, existing);
    if (index > 0 && index <= parent.children().size()) {
        Node* previous = parent.children()[index - 1].get();
        if (previous != nullptr && previous->isText()) {
            const std::u16string& text = previous->value();
            bool onlySpace = !text.empty();
            for (const char16_t ch : text) {
                if (ch != u' ' && ch != u'\t' && ch != u'\r' && ch != u'\n') {
                    onlySpace = false;
                    break;
                }
            }
            if (onlySpace) {
                parent.removeChild(previous);
            }
        }
    }
    parent.removeChild(existing);
}

/// Вставляет тег перед `before` (если он есть), иначе после `after` (если он
/// есть), иначе в конец.  Так `<CommandSource>` встаёт перед
/// `<ExtendedTooltip>` — в том же порядке, в каком его пишет платформа.
void writeTextTagBetween(Node& item, const std::u16string& tag, const std::u16string& value,
                         Node* before, Node* after) {
    if (value.empty()) {
        removeIfPresent(item, tag);
        return;
    }
    if (Node* existing = item.childLocal(tag)) {
        existing->setTextContent(value);
        return;
    }
    std::size_t index = item.children().size();
    if (before != nullptr) {
        index = childIndex(item, before);
    } else if (after != nullptr) {
        index = childIndex(item, after) + 1;
    }
    Node& element = item.insertElement(index, tag);
    element.appendText(value);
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

/// Метка времени резервной копии: `YYYYmmdd-HHMMSS`.
std::string backupTimestamp() {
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
    return suffix.str();
}

bool saveDocument(const std::filesystem::path& path,
                  v8::xml::XmlDocument& document, FormSaveResult* out) {
    const std::string outputBytes = document.serializeUtf8();

    // Резервная копия: правка XML должна быть обратимой без git.
    std::filesystem::path backup = path;
    backup += backupTimestamp();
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

/// Модуль формы лежит рядом с Form.xml: `<…>/Ext/Form/Module.bsl` — так его
/// кладёт платформа при выгрузке конфигурации (замер ADR-0193).
std::filesystem::path formModulePath(const std::filesystem::path& formPath) {
    return formPath.parent_path() / "Form" / "Module.bsl";
}

/// Текст файла модуля; файла может не быть — у формы без кода модуля нет.
std::u16string readModuleFile(const std::filesystem::path& modulePath) {
    std::ifstream input(modulePath, std::ios::binary);
    if (!input) {
        return {};
    }
    const std::string bytes((std::istreambuf_iterator<char>(input)),
                            std::istreambuf_iterator<char>());
    input.close();
    std::string_view view(bytes);
    if (view.size() >= 3 && static_cast<unsigned char>(view[0]) == 0xEF &&
        static_cast<unsigned char>(view[1]) == 0xBB &&
        static_cast<unsigned char>(view[2]) == 0xBF) {
        view.remove_prefix(3);
    }
    return v8::base::fromUtf8(view);
}

/// Дописывает заготовки процедур-обработчиков в `Ext/Form/Module.bsl`
/// (ADR-0193): директива и параметры — из замера корпуса, уже объявленные
/// процедуры не дублируются.  Файл модуля создаётся, если его не было.
bool writeFormHandlers(const std::filesystem::path& formPath, std::u16string_view tag,
                       const std::vector<EventBinding>& events, FormSaveResult* out) {
    if (events.empty()) {
        return true;
    }
    std::vector<v8::metadata::FormEventBinding> bindings;
    bindings.reserve(events.size());
    for (const EventBinding& event : events) {
        v8::metadata::FormEventBinding binding;
        binding.name = event.name;
        binding.handler = event.handler;
        bindings.push_back(std::move(binding));
    }
    const std::filesystem::path modulePath = formModulePath(formPath);
    std::u16string module =
        v8::metadata::normalizeFormModule(readModuleFile(modulePath));
    std::vector<std::u16string> created;
    std::u16string error;
    if (!v8::metadata::ensureFormHandlers(module, tag, bindings, &created, &error)) {
        out->error = v8::base::toUtf8(error);
        return false;
    }
    if (created.empty()) {
        return true;
    }
    // Резервная копия модуля: правка должна быть обратимой без git.
    if (std::filesystem::exists(modulePath)) {
        const std::string suffix = ".bak-" + backupTimestamp();
        std::filesystem::path backup = modulePath;
        backup += suffix;
        std::error_code copyError;
        std::filesystem::copy_file(modulePath, backup,
                                   std::filesystem::copy_options::overwrite_existing,
                                   copyError);
        if (copyError) {
            out->error = "не удалось создать резервную копию модуля: " +
                         copyError.message();
            return false;
        }
        const std::u8string backupUtf8 = backup.u8string();
        out->moduleBackup.assign(reinterpret_cast<const char*>(backupUtf8.data()),
                                 backupUtf8.size());
    }
    std::error_code directoryError;
    std::filesystem::create_directories(modulePath.parent_path(), directoryError);
    std::ofstream file(modulePath, std::ios::binary | std::ios::trunc);
    if (!file) {
        out->error = "не удалось открыть Module.bsl для записи";
        return false;
    }
    // Выгрузка платформы пишет модуль как UTF-8 с BOM; строки — CRLF.
    const std::string bom("\xEF\xBB\xBF");
    file.write(bom.data(), static_cast<std::streamsize>(bom.size()));
    const std::string text = v8::base::toUtf8(module);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.flush();
    if (!file) {
        out->error = "ошибка записи Module.bsl";
        return false;
    }
    for (const std::u16string& handler : created) {
        out->handlersCreated.push_back(v8::base::toUtf8(handler));
    }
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

std::u16string titleLocationText(int value) {
    switch (value) {
    case 0:
        return u"None";
    case 2:
        return u"Left";
    case 3:
        return u"Top";
    case 4:
        return u"Right";
    case 5:
        return u"Bottom";
    default:
        return u"Auto";
    }
}

void writeLocalizedTag(Node& item, const std::u16string& tag,
                       const std::u16string& value, Node* anchor) {
    Node* existing = item.childLocal(tag);
    if (value.empty()) {
        if (existing != nullptr) {
            removeIfPresent(item, tag);
        }
        return;
    }
    if (existing == nullptr) {
        const std::size_t index = anchor != nullptr ? childIndex(item, anchor) + 1 : 0;
        auto created = std::make_unique<Node>(NodeKind::Element);
        created->setName(tag);
        existing = item.insertChild(index, std::move(created));
    }
    Node* target = nullptr;
    for (const auto& child : existing->children()) {
        if (child->kind() != NodeKind::Element || child->localName() != u"item") {
            continue;
        }
        if (child->childValue(u"v8:lang") == u"ru" || child->childValue(u"lang") == u"ru") {
            target = child.get();
            break;
        }
        if (target == nullptr) {
            target = child.get();
        }
    }
    if (target == nullptr) {
        Node& localized = existing->appendElement(u"v8:item");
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

void writeBooleanTag(Node& item, const std::u16string& tag, bool value, bool defaultValue,
                     Node* anchor) {
    if (value == defaultValue) {
        removeIfPresent(item, tag);
        return;
    }
    insertValueAfter(item, tag, value ? u"true" : u"false", anchor);
}

void writeTextTag(Node& item, const std::u16string& tag, const std::u16string& value,
                  Node* anchor) {
    if (value.empty()) {
        removeIfPresent(item, tag);
    } else {
        insertValueAfter(item, tag, value, anchor);
    }
}

Node* findAnchor(Node& item, std::initializer_list<std::u16string_view> names) {
    for (const std::u16string_view name : names) {
        if (Node* node = item.childLocal(name)) {
            return node;
        }
    }
    return nullptr;
}

/// Последний из присутствующих детей с указанными именами.  По нему видно,
/// куда поставить новый тег заголовка формы: порядок тегов в выгрузке
/// платформы фиксирован (замер ADR-0197), а не все они в файле есть.
Node* lastOf(Node& item, std::initializer_list<std::u16string_view> names) {
    Node* found = nullptr;
    std::size_t foundIndex = 0;
    for (const std::u16string_view name : names) {
        Node* node = item.childLocal(name);
        if (node == nullptr) {
            continue;
        }
        const std::size_t index = childIndex(item, node);
        if (found == nullptr || index > foundIndex) {
            found = node;
            foundIndex = index;
        }
    }
    return found;
}

/// Слова платформенной выгрузки для свойств обычной группы — замер 8.3.27
/// (ADR-0185).  Пустая строка означает «не задано»: тег удаляется.
std::u16string spacingWord(int code) {
    switch (code) {
    case 1:
        return u"None";
    case 2:
        return u"Half";
    case 3:
        return u"Single";
    case 4:
        return u"OneAndHalf";
    case 5:
        return u"Double";
    default:
        return {};
    }
}

std::u16string throughAlignWord(int code) {
    switch (code) {
    case 0:
        return u"Use";
    case 1:
        return u"DontUse";
    default:
        return {};
    }
}

std::u16string childItemsWidthWord(int code) {
    switch (code) {
    case 1:
        return u"Equal";
    case 2:
        return u"LeftWide";
    case 3:
        return u"LeftWidest";
    case 4:
        return u"LeftNarrow";
    case 5:
        return u"LeftNarrowest";
    default:
        return {};
    }
}

std::u16string childrenAlignWord(int code) {
    switch (code) {
    case 2:
        return u"ItemsLeftTitlesLeft";
    case 3:
        return u"ItemsRightTitlesLeft";
    case 5:
        return u"ItemsRightTitlesRight";
    case 6:
        return u"TitlesLeftDataAuto";
    default:
        return {};
    }
}

/// Выравнивание: 0 — левое/верх, 1 — центр, 2 — правое/низ; -1 — не задано.
std::u16string alignWord(int code, bool vertical) {
    switch (code) {
    case 0:
        return vertical ? u"Top" : u"Left";
    case 1:
        return u"Center";
    case 2:
        return vertical ? u"Bottom" : u"Right";
    default:
        return {};
    }
}

std::u16string toolTipRepresentationWord(int code) {    switch (code) {
    case 1:
        return u"None";
    case 2:
        return u"Balloon";
    case 3:
        return u"Button";
    case 5:
        return u"ShowTop";
    case 6:
        return u"ShowLeft";
    case 7:
        return u"ShowBottom";
    case 8:
        return u"ShowRight";
    default:
        return {};
    }
}

bool isWhitespaceText(const Node* node) {
    if (node == nullptr || !node->isText()) {
        return false;
    }
    for (const char16_t ch : node->value()) {
        if (ch != u' ' && ch != u'\t' && ch != u'\r' && ch != u'\n') {
            return false;
        }
    }
    return true;
}

/// Отступ строки, на которой стоит узел: белое поле перед ним в родителе.
std::u16string lineIndentOf(Node& node) {
    Node* parent = node.parent();
    if (parent == nullptr) {
        return {};
    }
    const std::size_t index = childIndex(*parent, &node);
    for (std::size_t i = index; i > 0; --i) {
        if (isWhitespaceText(parent->children()[i - 1].get())) {
            return parent->children()[i - 1]->value();
        }
    }
    return {};
}

/// Шаг отступа файла: разница между отступом элемента и отступом его детей.
/// Так новый блок получает тот же шаг, что и остальная выгрузка (табуляция
/// платформы или пробелы EDT-проекта).
std::u16string indentStepOf(Node& node, const std::u16string& childIndent) {
    const std::u16string own = lineIndentOf(node);
    if (!own.empty() && childIndent.size() > own.size() &&
        childIndent.compare(0, own.size(), own) == 0) {
        std::u16string step = childIndent.substr(own.size());
        if (!step.empty()) {
            return step;
        }
    }
    return u"\t";
}

/// `<Events>` элемента или самой формы: обработчики добавляются, заменяются по
/// имени и снимаются; блок встаёт перед `<ChildItems>` — там его держит
/// платформа и у элемента (`<ContextMenu>`, `<ExtendedTooltip>`, `<Events>`), и
/// у формы (после `<AutoCommandBar>`), а пустой список удаляет блок.  Отступ
/// берётся у соседних строк, иначе выгрузка перестаёт быть построчной (замер
/// ADR-0191).
void writeEvents(Node& item, const std::vector<EventBinding>& events,
                 const std::vector<std::u16string>& removeEvents, bool clearEvents) {
    std::vector<EventBinding> merged;
    if (!clearEvents) {
        if (const Node* existing = item.childLocal(u"Events")) {
            for (const auto& child : existing->children()) {
                if (child->kind() != NodeKind::Element ||
                    child->localName() != u"Event") {
                    continue;
                }
                EventBinding binding;
                binding.name = child->attributeValue(u"name");
                binding.handler = v8::base::trim(child->textContent());
                if (!binding.name.empty() && !binding.handler.empty()) {
                    merged.push_back(std::move(binding));
                }
            }
        }
    }
    for (const std::u16string& name : removeEvents) {
        merged.erase(std::remove_if(merged.begin(), merged.end(),
                                    [&name](const EventBinding& binding) {
                                        return v8::base::equalsIgnoreCase(binding.name, name);
                                    }),
                     merged.end());
    }
    for (const EventBinding& binding : events) {
        if (binding.name.empty() || binding.handler.empty()) {
            continue;
        }
        bool replaced = false;
        for (EventBinding& existing : merged) {
            if (v8::base::equalsIgnoreCase(existing.name, binding.name)) {
                existing = binding;
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            merged.push_back(binding);
        }
    }
    removeIfPresent(item, u"Events");
    if (merged.empty()) {
        return;
    }
    // Место блока — перед `<ChildItems>` (там его держит платформа); у
    // элемента без детей — после последнего свойства.  Отступ строки берём у
    // соседнего элемента или у `<ChildItems>`, чтобы выгрузка осталась
    // построчной.
    std::size_t at = item.children().size();
    std::u16string lineIndent = u"\n\t\t\t";
    if (Node* childItems = item.childLocal(u"ChildItems")) {
        at = childIndex(item, childItems);
        if (at > 0 && isWhitespaceText(item.children()[at - 1].get())) {
            lineIndent = item.children()[at - 1]->value();
            --at;
        }
    } else {
        for (std::size_t i = item.children().size(); i > 0; --i) {
            Node* child = item.children()[i - 1].get();
            if (isWhitespaceText(child)) {
                continue;
            }
            if (child->isElement()) {
                if (i >= 2 && isWhitespaceText(item.children()[i - 2].get())) {
                    lineIndent = item.children()[i - 2]->value();
                }
                at = i;
                break;
            }
        }
    }
    auto indentNode = [](const std::u16string& value) {
        // Свежий текстовый узел сериализуется с экранированием, и CR из CRLF
        // файла вышел бы как `&#13;` (при следующем разборе — тот же CR, но
        // править выгрузку глазами неприятно).  Вставленные строки пишем с LF:
        // XML допускает оба перевода строки, а платформа при своей выгрузке
        // снова пишет CRLF.
        std::u16string text = value;
        text.erase(std::remove(text.begin(), text.end(), u'\r'), text.end());
        auto node = std::make_unique<Node>(NodeKind::Text);
        node->setValue(std::move(text));
        return node;
    };
    item.insertChild(at, indentNode(lineIndent));
    Node& block = item.insertElement(at + 1, u"Events");
    const std::u16string innerIndent = lineIndent + indentStepOf(item, lineIndent);
    for (const EventBinding& event : merged) {
        block.appendChild(indentNode(innerIndent));
        Node& element = block.appendElement(u"Event");
        element.setAttribute(u"name", event.name);
        element.appendText(event.handler);
    }
    block.appendChild(indentNode(lineIndent));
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

    if (edit.updateTooltip) {
        writeLocalizedTag(*item, u"ToolTip", edit.tooltip, item->childLocal(u"Title"));
    }
    if (edit.updateEnabled) {
        writeBooleanTag(*item, u"Enabled", edit.enabled, true,
                        findAnchor(*item, {u"Visible", u"DataPath", u"Title"}));
    }
    if (edit.updateReadOnly) {
        writeBooleanTag(*item, u"ReadOnly", edit.readOnly, false,
                        findAnchor(*item, {u"Enabled", u"Visible", u"DataPath", u"Title"}));
    }
    if (edit.updateTitleLocation) {
        if (edit.titleLocation == 1) {
            removeIfPresent(*item, u"TitleLocation");
        } else {
            writeTextTag(*item, u"TitleLocation", titleLocationText(edit.titleLocation),
                         findAnchor(*item, {u"ToolTip", u"Title", u"DataPath"}));
        }
    }
    if (edit.updateMultiLine) {
        writeBooleanTag(*item, u"MultiLine", edit.multiLine, false,
                        findAnchor(*item, {u"ExtendedEditMultipleValues", u"Title", u"DataPath"}));
    }
    if (edit.updateShowTitle) {
        writeBooleanTag(*item, u"ShowTitle", edit.showTitle, true,
                        findAnchor(*item, {u"Group", u"Title", u"DataPath"}));
    }
    // Представление закладок группы страниц и отображение группы кнопок —
    // замер 8.3.27 (ADR-0189).  У группы кнопок это `<Representation>` с
    // собственными словами (Auto/Compact), поэтому пишется отдельным ключом,
    // а не общим `representation` обычной группы.
    if (edit.updatePagesRepresentation) {
        writeTextTag(*item, u"PagesRepresentation", edit.pagesRepresentation,
                     findAnchor(*item, {u"Title", u"ToolTip"}));
    }
    if (edit.updateButtonGroupRepresentation) {
        writeTextTag(*item, u"Representation", edit.buttonGroupRepresentation,
                     findAnchor(*item, {u"ShowTitle", u"Title"}));
    }
    // Источник команд группы кнопок — замер 8.3.27 (ADR-0190): у группы кнопок
    // и командной панели это `<CommandSource>`; слова - Form,
    // FormCommandPanelGlobalCommands и Item.<имя>.  Платформа ставит тег после
    // заголовка и перед `<ExtendedTooltip>`.
    if (edit.updateCommandSource) {
        writeTextTagBetween(*item, u"CommandSource", edit.commandSource,
                            item->childLocal(u"ExtendedTooltip"),
                            findAnchor(*item, {u"Title", u"ShowTitle"}));
    }
    if (edit.updateOrientation) {
        writeTextTag(*item, u"Group", edit.orientation,
                     findAnchor(*item, {u"Title", u"DataPath"}));
    }
    if (edit.updateRepresentation) {
        writeTextTag(*item, u"Representation", edit.representation,
                     findAnchor(*item, {u"Group", u"Title"}));
    }
    if (edit.updateBehavior) {
        writeTextTag(*item, u"Behavior", edit.behavior,
                     findAnchor(*item, {u"Representation", u"Group", u"Title"}));
    }
    if (edit.updateCollapsed) {
        writeBooleanTag(*item, u"Collapsed", edit.collapsed, false,
                        findAnchor(*item, {u"Behavior", u"Group", u"Title"}));
    }
    if (edit.updateColumnsCount) {
        if (edit.columnsCount <= 0) {
            removeIfPresent(*item, u"ColumnsCount");
        } else {
            insertValueAfter(*item, u"ColumnsCount", numberText(edit.columnsCount),
                             findAnchor(*item, {u"Width", u"Title", u"Group"}));
        }
    }
    // Свойства обычной группы (ADR-0185): пишутся теми же словами, что даёт
    // платформенная выгрузка, а значение «не задано» удаляет тег — ровно так
    // платформа пишет только отличия от умолчаний.
    if (edit.updateToolTipRepresentation) {
        writeTextTag(*item, u"ToolTipRepresentation",
                     toolTipRepresentationWord(edit.toolTipRepresentation),
                     findAnchor(*item, {u"ReadOnly", u"Enabled", u"Title"}));
    }
    if (edit.updateHorizontalSpacing) {
        writeTextTag(*item, u"HorizontalSpacing", spacingWord(edit.horizontalSpacing),
                     findAnchor(*item, {u"VerticalSpacing", u"Behavior", u"Title"}));
    }
    if (edit.updateVerticalSpacing) {
        writeTextTag(*item, u"VerticalSpacing", spacingWord(edit.verticalSpacing),
                     findAnchor(*item, {u"HorizontalSpacing", u"Behavior", u"Title"}));
    }
    if (edit.updateThroughAlign) {
        writeTextTag(*item, u"ThroughAlign", throughAlignWord(edit.throughAlign),
                     findAnchor(*item, {u"BackColor", u"ShowLeftMargin", u"Title"}));
    }
    if (edit.updateShowLeftMargin) {
        writeBooleanTag(*item, u"ShowLeftMargin", edit.showLeftMargin, true,
                        findAnchor(*item, {u"ChildItemsWidth", u"Behavior", u"Title"}));
    }
    if (edit.updateChildItemsWidth) {
        writeTextTag(*item, u"ChildItemsWidth", childItemsWidthWord(edit.childItemsWidth),
                     findAnchor(*item, {u"ShowLeftMargin", u"Behavior", u"Title"}));
    }
    if (edit.updateChildrenAlign) {
        writeTextTag(*item, u"ChildrenAlign", childrenAlignWord(edit.childrenAlign),
                     findAnchor(*item, {u"ChildItemsWidth", u"Behavior", u"Title"}));
    }
    if (edit.updateControlRepresentation) {
        writeTextTag(*item, u"ControlRepresentation",
                     edit.controlRepresentation == 1 ? u"Picture" : std::u16string(),
                     findAnchor(*item, {u"ChildrenAlign", u"Behavior", u"Title"}));
    }
    if (edit.updateStretch) {
        if (edit.horizontalStretch < 0) {
            removeIfPresent(*item, u"HorizontalStretch");
        } else {
            writeBooleanTag(*item, u"HorizontalStretch", edit.horizontalStretch == 1, false,
                            findAnchor(*item, {u"Height", u"Width", u"Title"}));
        }
        if (edit.verticalStretch < 0) {
            removeIfPresent(*item, u"VerticalStretch");
        } else {
            writeBooleanTag(*item, u"VerticalStretch", edit.verticalStretch == 1, false,
                            findAnchor(*item, {u"HorizontalStretch", u"Height", u"Width", u"Title"}));
        }
    }
    if (edit.updateContentHorizontalAlign) {
        writeTextTag(*item, u"HorizontalAlign",
                     alignWord(edit.contentHorizontalAlign, false),
                     findAnchor(*item, {u"VerticalAlign", u"Behavior", u"Title"}));
    }
    if (edit.updateContentVerticalAlign) {
        writeTextTag(*item, u"VerticalAlign", alignWord(edit.contentVerticalAlign, true),
                     findAnchor(*item, {u"HorizontalAlign", u"Behavior", u"Title"}));
    }
    if (edit.updateGroupHorizontalAlign) {
        writeTextTag(*item, u"GroupHorizontalAlign", edit.groupHorizontalAlign,
                     findAnchor(*item, {u"GroupVerticalAlign", u"Behavior", u"Title"}));
    }
    if (edit.updateGroupVerticalAlign) {
        writeTextTag(*item, u"GroupVerticalAlign", edit.groupVerticalAlign,
                     findAnchor(*item, {u"GroupHorizontalAlign", u"Behavior", u"Title"}));
    }
    if (edit.updateBackColor) {
        writeTextTag(*item, u"BackColor", edit.backColor,
                     findAnchor(*item, {u"TitleTextColor", u"Behavior", u"Title"}));
    }
    if (edit.updateTitleTextColor) {
        writeTextTag(*item, u"TitleTextColor", edit.titleTextColor,
                     findAnchor(*item, {u"BackColor", u"Behavior", u"Title"}));
    }
    if (edit.updateCollapsedTitle) {
        writeLocalizedTag(*item, u"CollapsedRepresentationTitle", edit.collapsedTitle,
                          findAnchor(*item, {u"Collapsed", u"Behavior", u"Title"}));
    }
    // Шрифт заголовка, сочетание клавиш, формат, текущая строка и путь
    // заголовка — замер 8.3.27 (ADR-0186).  Снятие значения удаляет тег: так
    // платформа пишет только отличия от умолчаний.
    if (edit.updateTitleFont) {
        removeIfPresent(*item, u"TitleFont");
        const bool defined = edit.titleFont.defined || !edit.titleFont.styleRef.empty() ||
                             !edit.titleFont.faceName.empty()
                             || edit.titleFont.heightTenths > 0 || edit.titleFont.hasFlags;
        if (defined) {
            Node& font = insertElementAfter(*item, u"TitleFont",
                                            findAnchor(*item, {u"Title", u"DataPath"}));
            const bool styleItem = !edit.titleFont.styleRef.empty();
            // Ссылка на платформенный шрифт (`sys:DefaultGUIFont`) пишется
            // видом `WindowsFont` с начертаниями, элемент стиля — `StyleItem`
            // без них: так платформа отличает шрифт интерфейса от элемента
            // стиля конфигурации (ADR-0233).
            const bool windowsFont = isPlatformFontRef(edit.titleFont.styleRef);
            if (styleItem) {
                font.setAttribute(u"ref", edit.titleFont.styleRef);
            } else {
                font.setAttribute(u"faceName", edit.titleFont.faceName);
            }
            if (edit.titleFont.heightTenths > 0) {
                font.setAttribute(u"height", fontHeightText(edit.titleFont.heightTenths));
            }
            if (edit.titleFont.hasFlags || !styleItem || windowsFont) {
                font.setAttribute(u"bold", edit.titleFont.bold ? u"true" : u"false");
                font.setAttribute(u"italic", edit.titleFont.italic ? u"true" : u"false");
                font.setAttribute(u"underline", edit.titleFont.underline ? u"true" : u"false");
                font.setAttribute(u"strikeout", edit.titleFont.strikeout ? u"true" : u"false");
            }
            font.setAttribute(u"kind", windowsFont ? u"WindowsFont"
                                   : styleItem ? u"StyleItem"
                                               : u"Absolute");
            if (edit.titleFontScale != 100) {
                font.setAttribute(u"scale", numberText(edit.titleFontScale));
            }
        }
    }
    if (edit.updateFont) {
        removeIfPresent(*item, u"Font");
        const bool defined = edit.font.defined || !edit.font.styleRef.empty() ||
                             !edit.font.faceName.empty()
                             || edit.font.heightTenths > 0 || edit.font.hasFlags;
        if (defined) {
            // Платформа пишет `<Font>` после `ExtendedEditMultipleValues` у поля
            // ввода, после `CheckBoxType` у флажка и после `CommandName` у
            // кнопки, а у остальных видов полей и у надписи-подсказки
            // (`ExtendedTooltip`) тег идёт первым в своей части записи
            // (ADR-0187, ADR-0188).
            Node& font = insertElementAfter(
                *item, u"Font",
                findAnchor(*item, {u"CheckBoxType", u"ExtendedEditMultipleValues", u"EditMode",
                                   u"CommandName", u"Type", u"DataPath"}));
            const bool styleItem = !edit.font.styleRef.empty();
            const bool windowsFont = isPlatformFontRef(edit.font.styleRef);
            if (styleItem) {
                font.setAttribute(u"ref", edit.font.styleRef);
            } else {
                font.setAttribute(u"faceName", edit.font.faceName);
            }
            if (edit.font.heightTenths > 0) {
                font.setAttribute(u"height", fontHeightText(edit.font.heightTenths));
            }
            if (edit.font.hasFlags || !styleItem || windowsFont) {
                font.setAttribute(u"bold", edit.font.bold ? u"true" : u"false");
                font.setAttribute(u"italic", edit.font.italic ? u"true" : u"false");
                font.setAttribute(u"underline", edit.font.underline ? u"true" : u"false");
                font.setAttribute(u"strikeout", edit.font.strikeout ? u"true" : u"false");
            }
            // Платформенный шрифт (`sys:DefaultGUIFont`) платформа пишет
            // видом `WindowsFont` с начертаниями, элемент стиля — `StyleItem`
            // без них (ADR-0233).
            font.setAttribute(u"kind", windowsFont ? u"WindowsFont"
                                   : styleItem ? u"StyleItem"
                                               : u"Absolute");
            if (!styleItem) {
                // У собственного шрифта платформа пишет и масштаб (100 — умолчание).
                font.setAttribute(u"scale", numberText(edit.fontScale));
            }
        }
    }
    if (edit.updateShortcut) {
        writeTextTag(*item, u"Shortcut", edit.shortcut,
                     findAnchor(*item, {u"TitleFont", u"Enabled", u"Title"}));
    }
    if (edit.updateFormat) {
        writeLocalizedTag(*item, u"Format", edit.format,
                          findAnchor(*item, {u"Shortcut", u"TitleFont", u"Behavior", u"Title"}));
    }
    if (edit.updateCurrentRowUse) {
        Node& itemNode = *item;
        if (edit.currentRowUse == 2) {
            removeIfPresent(itemNode, u"CurrentRowUse");
        } else {
            insertValueAfter(itemNode, u"CurrentRowUse",
                             edit.currentRowUse == 1 ? u"DontUse" : u"Use",
                             findAnchor(itemNode, {u"Format", u"Shortcut", u"Behavior", u"Title"}));
        }
    }
    if (edit.updateTitleDataPath) {
        writeTextTag(*item, u"TitleDataPath", edit.titleDataPath,
                     findAnchor(*item, {u"Format", u"Shortcut", u"Behavior", u"Title"}));
    }
    // Обработчики событий `<Events>` — замер 8.3.27 (ADR-0191): добавление,
    // замена по имени события, снятие одного или всех; пустой итог удаляет блок.
    if (edit.updateEvents) {
        // Заготовки процедур — до записи XML: если процедуру создать нельзя
        // (сочетание вида элемента и события не измерено), Form.xml не меняется.
        if (edit.createHandlers &&
            !writeFormHandlers(path, item->localName(), edit.events, out)) {
            return false;
        }
        writeEvents(*item, edit.events, edit.removeEvents, edit.clearEvents);
    }

    if (edit.updateWidth) {
        if (edit.width > 0) {
            insertValueAfter(*item, u"Width", numberText(edit.width),
                             findAnchor(*item, {u"TitleLocation", u"ToolTip", u"Title", u"DataPath"}));
        } else {
            removeIfPresent(*item, u"Width");
        }
    }    if (edit.updateHeight) {
        if (edit.height > 0) {
            Node* anchor = item->childLocal(u"Width");
            if (anchor == nullptr) {
                anchor = findAnchor(*item, {u"TitleLocation", u"ToolTip", u"Title", u"DataPath"});
            }
            insertValueAfter(*item, u"Height", numberText(edit.height), anchor);
        } else {
            removeIfPresent(*item, u"Height");
        }
    }

    return saveDocument(path, document, out);
}

namespace {

/// Шаг отступа строки: белое поле после последнего перевода строки.  У
/// платформенной выгрузки это табуляция, у проекта EDT — пробелы.
std::u16string indentUnitOf(const std::u16string& lineIndent) {
    const std::size_t pos = lineIndent.find_last_of(u'\n');
    return pos == std::u16string::npos ? std::u16string() : lineIndent.substr(pos + 1);
}

/// Текстовый узел-отступ.  CR из CRLF-файла выкидывается: свежий узел
/// сериализуется с экранированием, и `&#13;` испортил бы выгрузку (так же
/// поступает `writeEvents`, ADR-0191).
std::unique_ptr<Node> indentText(const std::u16string& value) {
    if (value.empty()) {
        return nullptr;
    }
    std::u16string text = value;
    text.erase(std::remove(text.begin(), text.end(), u'\r'), text.end());
    auto node = std::make_unique<Node>(NodeKind::Text);
    node->setValue(std::move(text));
    return node;
}

/// Отступ строки нового тега заголовка: у соседа после `anchor`, иначе —
/// первого пробельного узла корня (пусто у формы, записанной в одну строку).
std::u16string headerLineIndent(Node& root, Node* anchor) {
    if (anchor != nullptr) {
        const std::size_t index = childIndex(root, anchor);
        if (index + 1 < root.children().size() &&
            isWhitespaceText(root.children()[index + 1].get())) {
            return root.children()[index + 1]->value();
        }
    }
    for (const auto& child : root.children()) {
        if (isWhitespaceText(child.get())) {
            return child->value();
        }
        if (child->isElement()) {
            break;
        }
    }
    return {};
}

/// Вставляет тег заголовка после `anchor` (пусто — перед первым элементом),
/// заводя перевод строки за тегом: выгрузка остаётся построчной.
Node& insertHeaderTag(Node& root, const std::u16string& tag, Node* anchor,
                      const std::u16string& lineIndent) {
    std::size_t at = anchor != nullptr ? childIndex(root, anchor) + 1 : 0;
    if (at < root.children().size() && isWhitespaceText(root.children()[at].get())) {
        ++at;
    }
    Node& element = root.insertElement(at, tag);
    if (auto indent = indentText(lineIndent)) {
        root.insertChild(at + 1, std::move(indent));
    }
    return element;
}

/// `<Title>` заголовка формы: локализованное значение в структуре платформы
/// (`<Title><v8:item><v8:lang>ru</v8:lang><v8:content>…`), с отступами
/// соседних строк.
void fillLocalizedHeaderTag(Node& element, std::u16string_view value,
                            const std::u16string& lineIndent) {
    const std::u16string unit = indentUnitOf(lineIndent);
    const std::u16string inner = lineIndent + unit;
    const std::u16string innerContent = inner + unit;
    if (auto indent = indentText(inner)) {
        element.appendChild(std::move(indent));
    }
    Node& item = element.appendElement(u"v8:item");
    if (auto indent = indentText(innerContent)) {
        item.appendChild(std::move(indent));
    }
    Node& lang = item.appendElement(u"v8:lang");
    lang.appendText(u"ru");
    if (auto indent = indentText(innerContent)) {
        item.appendChild(std::move(indent));
    }
    Node& content = item.appendElement(u"v8:content");
    content.appendText(std::u16string(value));
    if (auto indent = indentText(inner)) {
        item.appendChild(std::move(indent));
    }
    // Закрывающий тег стоит на строке с отступом самого заголовка.
    if (auto indent = indentText(lineIndent)) {
        element.appendChild(std::move(indent));
    }
}

/// Тег заголовка с текстовым значением: существующий правится на месте,
/// отсутствующий вставляется за `anchor`, пустое значение снимает тег — так
/// платформа обходится со значениями по умолчанию (замер ADR-0197).
void writeHeaderValue(Node& root, const std::u16string& tag,
                      const std::u16string& value, Node* anchor) {
    if (value.empty()) {
        removeIfPresent(root, tag);
        return;
    }
    if (Node* existing = root.childLocal(tag)) {
        existing->setTextContent(value);
        return;
    }
    Node& element = insertHeaderTag(root, tag, anchor, headerLineIndent(root, anchor));
    element.appendText(value);
}

}  // namespace

bool saveFormSettings(const std::filesystem::path& path,
                      const FormHeaderEdit& header,
                      const std::vector<EventBinding>& events,
                      const std::vector<std::u16string>& removeEvents,
                      bool clearEvents,
                      FormSaveResult* result,
                      bool createHandlers) {
    FormSaveResult local;
    FormSaveResult* out = result != nullptr ? result : &local;
    *out = FormSaveResult();

    v8::xml::XmlDocument document;
    if (!readDocument(path, &document, out)) {
        return false;
    }
    Node* root = document.documentElement();
    if (root == nullptr || root->localName() != u"Form") {
        out->error = "в файле нет корневого элемента Form";
        return false;
    }

    const bool writeEventSet = clearEvents || !events.empty() || !removeEvents.empty();
    if (writeEventSet && createHandlers &&
        !writeFormHandlers(path, u"Form", events, out)) {
        return false;
    }

    // Порядок тегов заголовка в выгрузке платформы: Title, Width,
    // WindowOpeningMode, AutoTitle, CommandBarLocation, VerticalScroll
    // (замер ADR-0197), поэтому каждый новый тег встаёт за последним
    // присутствующим из предыдущих.
    if (header.updateTitle) {
        Node* titleNode = root->childLocal(u"Title");
        if (header.title.empty()) {
            removeIfPresent(*root, u"Title");
        } else if (titleNode == nullptr) {
            const std::u16string lineIndent = headerLineIndent(*root, nullptr);
            titleNode = &insertHeaderTag(*root, u"Title", nullptr, lineIndent);
            fillLocalizedHeaderTag(*titleNode, header.title, lineIndent);
        } else {
            writeLocalizedTag(*root, u"Title", header.title, nullptr);
        }
    }
    if (header.updateAutoTitle) {
        // Автозаголовок идёт после WindowOpeningMode, поэтому якорь — самый
        // поздний из уже стоящих тегов этой группы, а не только Title.
        writeHeaderValue(*root, u"AutoTitle",
                         header.autoTitle ? std::u16string() : u"false",
                         lastOf(*root, {u"Title", u"Width", u"WindowOpeningMode"}));
    }
    if (header.updateCommandBarLocation) {
        // Для «Авто» платформа тег не пишет — его снимает пустое значение.
        writeHeaderValue(*root, u"CommandBarLocation",
                         commandBarLocationWord(header.commandBarLocation),
                         lastOf(*root, {u"Title", u"Width", u"WindowOpeningMode",
                                        u"AutoTitle"}));
    }
    if (header.updateVerticalScroll) {
        // Тег отсутствует для `auto` — как в выгрузке платформы (замер
        // ADR-0197); остальные значения пишутся словом выгрузки.
        const std::u16string word = header.verticalScroll == ScrollPolicy::Auto
                                        ? std::u16string()
                                        : scrollPolicyWord(header.verticalScroll);
        writeHeaderValue(*root, u"VerticalScroll", word,
                         lastOf(*root, {u"Title", u"Width", u"WindowOpeningMode",
                                        u"AutoTitle", u"CommandBarLocation"}));
    }

    // Блок событий формы стоит между `<AutoCommandBar>` и `<ChildItems>`;
    // `writeEvents` ставит его перед `<ChildItems>` — то же место (ADR-0191).
    if (writeEventSet) {
        writeEvents(*root, events, removeEvents, clearEvents);
    }

    return saveDocument(path, document, out);
}

bool saveFormHeaderProperties(const std::filesystem::path& path,
                              const FormHeaderEdit& edit,
                              FormSaveResult* result) {
    return saveFormSettings(path, edit, {}, {}, false, result, false);
}

bool saveFormEvents(const std::filesystem::path& path,
                    const std::vector<EventBinding>& events,
                    const std::vector<std::u16string>& removeEvents,
                    bool clearEvents,
                    FormSaveResult* result,
                    bool createHandlers) {
    FormHeaderEdit header;
    return saveFormSettings(path, header, events, removeEvents, clearEvents, result,
                            createHandlers);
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



