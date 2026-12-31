// Ported in part from qtv8reader (MIT), original: src/core/FormReader.cpp.
//
// Разбор двоичной записи управляемой формы: заголовок, дерево элементов,
// реквизиты, команды и модуль.  Помимо них читаются геометрия, цвета, ссылки
// на элементы стиля, картинки с представлением и шрифты (ADR-0125…0135);
// рамки и формат чисел пока остаются за рамками разбора.

#include "v8/form/form.h"

#include "form_fonts.h"
#include "form_platform_columns.h"

#include "v8/form/form_styles.h"
#include "v8/base/string_utils.h"
#include "v8/metadata/cf_text.h"
#include "v8/metadata/config_writer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace v8::form {
namespace {

using metadata::cf::TextNode;

constexpr std::size_t kNoIndex = static_cast<std::size_t>(-1);

// GUID коллекций из ссылки «источник команд» группы кнопок (замер 8.3.27,
// ADR-0190): коллекция элементов формы — команды самой формы и команды
// элемента, отдельная коллекция — глобальные команды командной панели.
constexpr std::u16string_view kFormItemsCollectionGuid =
    u"02023637-7868-4a5f-8576-835a76e0c9ba";
constexpr std::u16string_view kGlobalCommandsCollectionGuid =
    u"2ef6d6fa-847a-485e-8684-d37a3ab5efb8";

bool isSpaceChar(char16_t ch) {
    switch (ch) {
    case u' ':
    case u'\t':
    case u'\r':
    case u'\n':
    case u'\v':
    case u'\f':
    case 0x00A0:
        return true;
    default:
        return false;
    }
}

std::u16string_view trimView(std::u16string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && isSpaceChar(text[begin])) {
        ++begin;
    }
    while (end > begin && isSpaceChar(text[end - 1])) {
        --end;
    }
    return text.substr(begin, end - begin);
}

bool hasFormPrefix(std::u16string_view text) {
    return text.compare(0, 3, u"{2,") == 0 || text.compare(0, 3, u"{3,") == 0
        || text.compare(0, 3, u"{4,") == 0;
}

int toInt(std::int64_t value) {
    return static_cast<int>(value);
}

int integerChild(const TextNode& node, std::size_t index) {
    const TextNode* child = node.child(index);
    if (child == nullptr || !child->isInteger()) {
        return -1;
    }
    return toInt(child->toInteger());
}

int layoutInteger(const TextNode& layout, std::size_t index) {
    return integerChild(layout, index);
}

// Класс элемента формы записан числом, и у одного и того же класса тегов
// Form.xml встречается несколько чисел: при изменении записи класса платформа
// выдаёт ему новый код, старый больше не пишет.  Коды идут семействами, и
// внутри семейства номер обозначает только этот класс.
bool isFieldCode(int typeCode) {
    return typeCode == 32 || typeCode == 33 || typeCode == 34
        || typeCode == 35 || typeCode == 37;
}

bool isButtonCode(int typeCode, int formVersion = 4) {
    if (formVersion == 2) {
        return typeCode == 22;
    }
    return typeCode == 25 || typeCode == 28 || typeCode == 29
        || typeCode == 30 || typeCode == 31;
}

bool isTableCode(int typeCode, int formVersion = 4) {
    if (formVersion == 2) {
        return typeCode == 47;
    }
    return typeCode == 48 || typeCode == 49 || typeCode == 50
        || typeCode == 51 || typeCode == 53 || typeCode == 54
        || typeCode == 55;
}

bool isDecorationCode(int typeCode) {
    return typeCode == 8 || typeCode == 10 || typeCode == 11 || typeCode == 12;
}

bool isGroupCode(int typeCode, int formVersion = 4) {
    if (formVersion == 2) {
        return typeCode == 19;
    }
    return typeCode == 19 || typeCode == 21 || typeCode == 22;
}

bool isAdditionCode(int typeCode) {
    return typeCode == 3 || typeCode == 4 || typeCode == 5;
}

bool isItemNode(const TextNode& node) {
    if (!node.isList() || node.children.size() < 2) {
        return false;
    }
    const TextNode* code = node.child(0);
    const TextNode* ref = node.child(1);
    return code != nullptr && code->isInteger() && ref != nullptr && ref->isList()
        && ref->children.size() >= 2 && ref->child(0)->isInteger()
        && ref->child(1)->isGuid();
}

bool isServiceToken(std::u16string_view value) {
    constexpr std::u16string_view kTokens[] = {
        u"Pattern", u"S", u"#", u"B", u"N", u"D",
        u"U",       u"G", u"L", u"T", u"F", u"P",
    };
    for (const std::u16string_view token : kTokens) {
        if (value == token) {
            return true;
        }
    }
    return false;
}

bool isIdentifierScalar(const TextNode& node) {
    if (!node.isScalar()) {
        return false;
    }
    const std::u16string value = node.scalar();
    if (value.empty() || (value[0] >= u'0' && value[0] <= u'9') || value[0] == u'-') {
        return false;
    }
    if (node.isGuid()) {
        return false;
    }
    return !isServiceToken(value);
}

std::u16string findName(const TextNode& node, std::size_t start,
                        std::size_t* nameIndex = nullptr) {
    for (std::size_t i = start; i < node.children.size(); ++i) {
        const TextNode* child = node.child(i);
        if (child != nullptr && isIdentifierScalar(*child)) {
            if (nameIndex != nullptr) {
                *nameIndex = i;
            }
            return child->scalar();
        }
    }
    if (nameIndex != nullptr) {
        *nameIndex = kNoIndex;
    }
    return std::u16string();
}

// В контейнере переводы строк записаны парой \r\n, а Form.xml — одним \n.
// Платформа показывает одинаковый текст, поэтому выравниваем: иначе подсказки
// и заголовки расходятся с эталоном при сверке моделей.
std::u16string normalizedText(const std::u16string& text) {
    std::u16string united;
    united.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char16_t ch = text[i];
        if (ch == u'\r') {
            if (i + 1 < text.size() && text[i + 1] == u'\n') {
                ++i;
            }
            united += u'\n';
        } else {
            united += ch;
        }
    }

    // Хвостовые пробелы строк выгрузка Form.xml не сохраняет.
    std::u16string result;
    result.reserve(united.size());
    std::size_t start = 0;
    for (;;) {
        std::size_t end = united.find(u'\n', start);
        const bool hasNewline = end != std::u16string::npos;
        if (!hasNewline) {
            end = united.size();
        }
        std::size_t contentEnd = end;
        while (contentEnd > start
               && (united[contentEnd - 1] == u' ' || united[contentEnd - 1] == u'\t')) {
            --contentEnd;
        }
        result.append(united, start, contentEnd - start);
        if (!hasNewline) {
            break;
        }
        result += u'\n';
        start = end + 1;
    }
    return result;
}

// Ищет первый локализованный текст {"ru", "..."} в дочерних списках,
// не заходя в дочерние элементы формы.
std::u16string localizedText(const TextNode& node, int depth = 0) {
    if (depth > 3 || !node.isList()) {
        return std::u16string();
    }
    for (const TextNode& child : node.children) {
        if (!child.isList() || child.children.size() < 2) {
            continue;
        }
        if (isItemNode(child)) {
            continue;
        }
        const TextNode* lang = child.child(0);
        const TextNode* value = child.child(1);
        if (lang != nullptr && value != nullptr && lang->isScalar() && value->isScalar()
            && lang->scalar() == u"ru" && !value->scalar().empty()) {
            return normalizedText(value->scalar());
        }
        const std::u16string nested = localizedText(child, depth + 1);
        if (!nested.empty()) {
            return nested;
        }
    }
    return std::u16string();
}

// Заголовок и подсказка элемента записаны одинаковыми записями:
// пустая — ["1","0"], с текстом — ["1","1",["ru","…"]].  В дереве рядом
// бывают и другие записи, поэтому проверяем форму, а не только текст.
bool localizedRecord(const TextNode& node, std::u16string* text) {
    if (!node.isList() || node.children.size() < 2) {
        return false;
    }
    const TextNode* flag = node.child(0);
    const TextNode* kind = node.child(1);
    if (flag == nullptr || !flag->isScalar() || flag->scalar() != u"1") {
        return false;
    }
    if (kind == nullptr || !kind->isScalar()) {
        return false;
    }
    const std::u16string code = kind->scalar();
    if (code == u"0" && node.children.size() == 2) {
        text->clear();
        return true;
    }
    if (code == u"1" && node.children.size() >= 3) {
        *text = localizedText(node);
        return true;
    }
    return false;
}

// Представление значения из списка выбора: локализованный текст лежит глубже,
// чем в свойствах элемента ({1, 1, {"ru", "..."}} внутри типизированной
// ссылки), поэтому идём по вложенным спискам до самого значения.
void collectLocalizedDeep(const TextNode& node, std::u16string* out, int depth = 0) {
    if (depth > 8 || !out->empty() || !node.isList()) {
        return;
    }
    if (node.children.size() == 3) {
        const TextNode* first = node.child(0);
        const TextNode* second = node.child(1);
        const TextNode* pair = node.child(2);
        if (first != nullptr && first->isInteger() && second != nullptr && second->isInteger()
            && pair != nullptr && pair->isList() && pair->children.size() == 2) {
            const TextNode* lang = pair->child(0);
            const TextNode* text = pair->child(1);
            if (lang != nullptr && text != nullptr && lang->isScalar() && text->isScalar()
                && lang->scalar() == u"ru" && !text->scalar().empty()) {
                *out = text->scalar();
                return;
            }
        }
    }
    for (const TextNode& child : node.children) {
        collectLocalizedDeep(child, out, depth + 1);
        if (!out->empty()) {
            return;
        }
    }
}

// Подпись элемента списка выбора — типизированное значение {"S", "Первый"}:
// у строкового реквизита оно лежит ссылкой на значение внутри записи формы
// ("#", GUID, {0, 1, {S, текст}, …}).  collectLocalizedDeep ищет заголовок в
// виде {1, 1, {ru, текст}} и такое значение не находит, поэтому переключатель
// оставался без подписей и рендерер рисовал «<Значение 1>».
void collectTypedValueText(const TextNode& node, std::u16string* out, int depth = 0) {
    if (depth > 8 || !out->empty() || !node.isList()) {
        return;
    }
    if (node.children.size() >= 2) {
        const TextNode* kind = node.child(0);
        const TextNode* value = node.child(1);
        if (kind != nullptr && kind->isScalar() && value != nullptr && value->isScalar()
            && (kind->scalar() == u"S" || kind->scalar() == u"N"
                || kind->scalar() == u"B")
            && !value->scalar().empty()) {
            *out = value->scalar();
            return;
        }
    }
    for (const TextNode& child : node.children) {
        collectTypedValueText(child, out, depth + 1);
        if (!out->empty()) {
            return;
        }
    }
}

// Список выбора поля хранится в записи макета блоком
// {3, количество, "", значение, флаги, "", значение, флаги, ...}.
// Представления заданы в самой форме, поэтому подписи переключателей можно
// взять отсюда: у остальных элементов представления приходят из метаданных
// и в форме не записаны.
bool readChoiceBlock(const TextNode& node, std::vector<std::u16string>* target, int depth = 0) {
    if (!node.isList() || depth > 6) {
        return false;
    }
    if (node.children.size() >= 5) {
        const TextNode* code = node.child(0);
        const TextNode* count = node.child(1);
        if (code != nullptr && code->isScalar() && code->scalar() == u"3"
            && count != nullptr && count->isInteger()) {
            const int items = toInt(count->toInteger());
            if (items > 0
                && node.children.size() == static_cast<std::size_t>(2 + 3 * items)) {
                std::vector<std::u16string> names;
                names.reserve(static_cast<std::size_t>(items));
                for (int i = 1; i <= items; ++i) {
                    std::u16string text;
                    const TextNode* value =
                        node.child(static_cast<std::size_t>(2 * i + 1));
                    if (value != nullptr) {
                        collectLocalizedDeep(*value, &text);
                        if (text.empty()) {
                            collectTypedValueText(*value, &text);
                        }
                    }
                    names.push_back(std::move(text));
                }
                *target = std::move(names);
                return true;
            }
        }
    }
    for (const TextNode& child : node.children) {
        if (readChoiceBlock(child, target, depth + 1)) {
            return true;
        }
    }
    return false;
}

// Узел макета группы {23|28|29, ...}: в нём лежат ориентация (1), выделение
// (3), показ заголовка (4) и поведение (10–12).  Код узла зависит от сборки,
// которой сделана форма; по составу полей записи они совпадают.  Второе поле
// узла — целое (ориентация), и по нему узел отличается от элемента-ребёнка:
// у того второе поле — ссылка {номер, GUID}.
const TextNode* findLayoutNode(const TextNode& node, int formVersion = 4) {
    for (std::size_t i = 2; i < node.children.size(); ++i) {
        const TextNode& child = node.children[i];
        if (!child.isList() || child.children.size() <= 2) {
            continue;
        }
        const TextNode* first = child.child(0);
        if (first == nullptr) {
            continue;
        }
        const bool isLayout =
            (first->isInteger()
             && (first->toInteger() == 29 || first->toInteger() == 28
                 || first->toInteger() == 23
                 || (formVersion == 2 && first->toInteger() == 17)))
            || (first->isScalar()
                && (first->scalar() == u"29" || first->scalar() == u"28"
                    || first->scalar() == u"23"));
        if (!isLayout) {
            continue;
        }
        // Второе поле макета — целое, у элемента-ребёнка — ссылка {номер, GUID}.
        const TextNode* orientation = child.child(1);
        if (orientation == nullptr || !orientation->isInteger()) {
            continue;
        }
        return &child;
    }
    return nullptr;
}

// Блок расположения по коду первого поля.  Годится и там, где второе поле
// блока — не число: у страницы это `{18,…}` (запись рамки), у группы кнопок —
// `{2,…}`, у группы страниц — `{4,…}` (замер ADR-0189).
const TextNode* findBlockByCode(const TextNode& node, std::int64_t code) {
    for (const TextNode& child : node.children) {
        if (!child.isList() || child.children.empty()) {
            continue;
        }
        const TextNode* first = child.child(0);
        if (first != nullptr && first->isInteger() && first->toInteger() == code) {
            return &child;
        }
    }
    return nullptr;
}

// Версия сериализации формы — корневой код списка: 4 у формата платформы
// 8.3, 3 у форм, записанных более старой платформой, 2 у форм совместимости
// 8.0–8.3.15.  Все версии кладут заголовок вторым элементом, модуль —
// третьим, реквизиты — четвёртым, команды — шестым, а поля заголовка,
// которые читает разбор (автозаголовок — 9, заголовок — 10, командная
// панель — 17), стоят на тех же местах.
int formFormatVersion(const TextNode& root) {
    if (!root.isList() || root.children.empty()) {
        return -1;
    }
    const TextNode* marker = root.child(0);
    if (marker == nullptr || !marker->isInteger()) {
        return -1;
    }
    const int version = toInt(marker->toInteger());
    return version >= 2 && version <= 4 ? version : -1;
}

FieldKind fieldKindFromCode(int code) {
    switch (code) {
    case 1:
        return FieldKind::Label;
    case 2:
        return FieldKind::Input;
    case 3:
        return FieldKind::CheckBox;
    case 4:
        return FieldKind::Picture;
    case 5:
        return FieldKind::RadioButton;
    case 6:
        return FieldKind::SpreadSheetDocument;
    case 7:
        return FieldKind::TextDocument;
    case 8:
        return FieldKind::Calendar;
    case 9:
        return FieldKind::ProgressBar;
    case 10:
        return FieldKind::TrackBar;
    case 11:
        return FieldKind::Chart;
    case 14:
        return FieldKind::GraphicalSchema;
    case 15:
        return FieldKind::HTMLDocument;
    case 17:
        return FieldKind::FormattedDocument;
    case 19:
        return FieldKind::Planner;
    case 20:
        return FieldKind::PDFDocument;
    default:
        return FieldKind::Unknown;
    }
}

// Запись макета поля: список не короче восьми полей, первый элемент которого —
// код раскладки.  Код зависит от вида поля: поле ввода — 36 или 32, надпись и
// флажок — 11, поле-картинка — 10, календарь — 6.  Остальные виды записываются
// теми же записями с другими кодами (13 — табличный документ, 5 — текстовый,
// 3 — графсхема и HTML, 1 — диаграмма, 2 — ползунок, 4 — индикатор).  Сверено
// с Form.xml на формах «Авансового отчёта» УТ 11.5.22 и БП 3.0.
bool isFieldLayoutCode(FieldKind kind, std::u16string_view code) {
    switch (kind) {
    case FieldKind::Input:
        return code == u"36" || code == u"32";
    case FieldKind::Label:
    case FieldKind::CheckBox:
        return code == u"11";
    case FieldKind::Picture:
        return code == u"10";
    case FieldKind::Calendar:
        return code == u"6";
    case FieldKind::SpreadSheetDocument:
        return code == u"13";
    case FieldKind::TextDocument:
        return code == u"5";
    case FieldKind::GraphicalSchema:
    case FieldKind::HTMLDocument:
        return code == u"3";
    case FieldKind::Chart:
        return code == u"1";
    case FieldKind::TrackBar:
        return code == u"2";
    case FieldKind::ProgressBar:
        return code == u"4";
    default:
        // Вид не прочитался — принимаем записи тех видов, у которых размеры
        // стоят на первых местах.
        return code == u"36" || code == u"32" || code == u"11" || code == u"10"
            || code == u"6";
    }
}

// Растяжение (HorizontalStretch/VerticalStretch) записано только у полей
// ввода (36 и 32), надписей и флажков (11), поля-картинки (10) и календаря (6):
// у остальных видов на этих местах стоят другие числа.
bool fieldLayoutHasStretch(std::u16string_view code) {
    return code == u"36" || code == u"32" || code == u"11" || code == u"10"
        || code == u"6";
}

// Блок пределов размера: AutoMaxWidth, MaxWidth, (поле не используется),
// AutoMaxHeight, MaxHeight.  Начало блока зависит от вида поля и кода записи:
// у поля ввода — сорок девятое поле, у надписи и флажка — пятнадцатое,
// у HTML-документа — шестое, у форматированного документа — одиннадцатое,
// у поля табличного документа — двадцатое.
int fieldLimitsBlockStart(FieldKind kind, std::u16string_view code) {
    switch (kind) {
    case FieldKind::Input:
        return code == u"36" || code == u"32" ? 49 : -1;
    case FieldKind::Label:
    case FieldKind::CheckBox:
        return code == u"11" ? 15 : -1;
    case FieldKind::Picture:
        // Поле-картинка: `<AutoMaxWidth>`false, `<MaxWidth>10</MaxWidth>`,
        // `<AutoMaxHeight>false</AutoMaxHeight>`, `<MaxHeight>5</MaxHeight>`
        // заполнения «Подключение водителя» обработки «Взаимодействие МПЭПД»
        // стоят в записи `{10,…}` на местах 17…21 — 0, 10, 0, 0, 5.
        return code == u"10" ? 17 : -1;
    case FieldKind::HTMLDocument:
        return code == u"3" ? 6 : -1;
    case FieldKind::FormattedDocument:
        return code == u"1" ? 11 : -1;
    case FieldKind::SpreadSheetDocument:
        return code == u"13" ? 20 : -1;
    default:
        return -1;
    }
}

/// Запись макета поля: ищется по коду раскладки, а не по номеру поля, потому
/// что запись стоит на разных местах в зависимости от вида поля и его
/// необязательных блоков (действия, картинки, подсказки).
const TextNode* findFieldLayoutRecord(const TextNode& node, FieldKind kind,
                                      std::u16string* code, int formVersion = 4) {
    for (const TextNode& child : node.children) {
        if (!child.isList() || child.children.size() < 8) {
            continue;
        }
        const TextNode* first = child.child(0);
        if (first == nullptr || !first->isScalar()) {
            continue;
        }
        const std::u16string value = first->scalar();
        // В форме версии 2 поле ввода записано старым кодом 30.  Состав
        // записи тот же, что у современного 36: те же ширина, высота,
        // растяжение, флаги кнопок и TextEdit.
        const bool legacyInput =
            formVersion == 2 && kind == FieldKind::Input && value == u"30";
        if (!legacyInput && !isFieldLayoutCode(kind, value)) {
            continue;
        }
        if (code != nullptr) {
            *code = legacyInput ? u"36" : value;
        }
        return &child;
    }
    return nullptr;
}

/// Целое поле записи: -1, если поле отсутствует или записано не числом.
int slotInteger(const TextNode& record, std::size_t index) {
    const TextNode* child = record.child(index);
    if (child == nullptr || !child->isInteger()) {
        return -1;
    }
    return toInt(child->toInteger());
}

/// Признак растяжения: 0 — false, 1 — true, 2 — значение по умолчанию
/// (платформа тег в Form.xml не пишет).
void readStretchFlag(int code, bool* value, bool* present) {
    if (code != 0 && code != 1) {
        return;
    }
    *value = code == 1;
    *present = true;
}

/// Пределы ширины элемента: `<AutoMaxWidth>` и `<MaxWidth>` парой, как их
/// пишет платформа.  Единица у `AutoMaxWidth` — значение по умолчанию (тег не
/// пишется), ноль — `<AutoMaxWidth>false</AutoMaxWidth>`; `MaxWidth` тогда и
/// есть ширина элемента.  Блок стоит на своём месте для каждого вида: у кнопки
/// — через двадцать девять полей после имени, у декорации — через двадцать
/// одно (замер 8.3.27: «Подписка» формы «Новости» даёт 0 и 25 при
/// `<AutoMaxWidth>false</AutoMaxWidth><MaxWidth>25</MaxWidth>`, надпись
/// «Отсканируйте QR-код…» обработки «Поиск документа по QR-коду» — 0 и 53,
/// кнопки и декорации без этих тегов — 1 и 0).
void readWidthLimits(const TextNode& node, std::size_t index, Item* item) {
    if (integerChild(node, index) == 0) {
        item->hasAutoMaxWidth = true;
        item->autoMaxWidth = false;
    }
    const int maxWidth = integerChild(node, index + 1);
    if (maxWidth > 0) {
        item->hasMaxWidth = true;
        item->maxWidthUnits = maxWidth;
    }
}

// ---------------------------------------------------------------- цвета ----

// Запись цвета `{3, режим, …}`:
//   0 — абсолютный цвет числом (0x00BBGGRR, как COLORREF Windows);
//   2 — web-цвет номером известного цвета (48 — Gainsboro);
//   3 — ссылка на стиль: `{0, GUID}` у стиля конфигурации, `{код}` у стиля
//       платформы (отрицательное число);
//   4 — цвет не задан.
// Стилем называется и элемент стиля конфигурации («ИтогиФон»), и стиль
// платформы («SpecialTextColor»); имя первого ещё неизвестно на этом слое,
// поэтому оно записывается токеном `style-guid:<GUID>` и раскрывается
// `applyStyleNames` по конфигурации.
const std::pair<int, const char16_t*>* platformStyleNames() {
    static const std::pair<int, const char16_t*> kNames[] = {
        {-1, u"FormBackColor"},
        {-16, u"SpecialTextColor"},
        {-22, u"BorderColor"},
        {-23, u"ToolTipBackColor"},
        {-35, u"TableHeaderBackColor"},
        {-46, u"AccentColor"},
        {0, nullptr},
    };
    return kNames;
}

std::u16string webColorName(int index) {
    static const std::pair<int, const char16_t*> kColors[] = {
        {8, u"Black"},        {10, u"Blue"},        {20, u"Cream"},
        {21, u"Crimson"},     {23, u"DarkBlue"},    {26, u"DarkGray"},
        {33, u"DarkRed"},     {37, u"DarkSlateGray"}, {44, u"FireBrick"},
        {46, u"ForestGreen"}, {48, u"Gainsboro"},   {49, u"GhostWhite"},
        {50, u"Gold"},        {52, u"Gray"},        {53, u"Green"},
        {55, u"HoneyDew"},    {64, u"LemonChiffon"}, {67, u"LightCyan"},
        {71, u"LightGray"},   {72, u"LightPink"},   {79, u"LightYellow"},
        {84, u"Maroon"},      {87, u"MediumGray"},  {98, u"MistyRose"},
        {105, u"Orange"},     {119, u"Red"},        {128, u"Silver"},
        {130, u"SlateBlue"},  {134, u"SteelBlue"},  {138, u"Tomato"},
        {140, u"Violet"},     {141, u"VioletRed"},  {144, u"WhiteSmoke"},
        {145, u"Yellow"},
    };
    for (const auto& color : kColors) {
        if (color.first == index) {
            return color.second;
        }
    }
    return {};
}

std::u16string absoluteColorText(std::int64_t color) {
    if (color <= 0) {
        return {};
    }
    constexpr char16_t kDigits[] = u"0123456789ABCDEF";
    const auto byte = [](std::int64_t value, int shift) {
        return static_cast<int>((value >> shift) & 0xFF);
    };
    std::u16string text = u"#";
    for (const int component : {byte(color, 0), byte(color, 8), byte(color, 16)}) {
        text += kDigits[(component >> 4) & 0x0F];
        text += kDigits[component & 0x0F];
    }
    return text;
}

std::u16string colorFromRecord(const TextNode& record) {
    if (!record.isList() || record.children.size() < 2) {
        return {};
    }
    const TextNode* tag = record.child(0);
    if (tag == nullptr || !tag->isScalar() || tag->scalar() != u"3") {
        return {};
    }
    const TextNode* modeNode = record.child(1);
    if (modeNode == nullptr || !modeNode->isScalar()) {
        return {};
    }
    const std::u16string mode = modeNode->scalar();
    const TextNode* payload = record.child(2);
    if (mode == u"0" || mode == u"2") {
        const TextNode* value =
            payload != nullptr && payload->isList() ? payload->child(0) : nullptr;
        if (value == nullptr || !value->isInteger()) {
            return {};
        }
        if (mode == u"2") {
            const std::u16string name = webColorName(toInt(value->toInteger()));
            return name.empty() ? std::u16string() : u"web:" + name;
        }
        return absoluteColorText(value->toInteger());
    }
    if (mode != u"3" || payload == nullptr || !payload->isList()) {
        return {};
    }
    if (payload->children.size() >= 2 && payload->child(1)->isGuid()) {
        return u"style-guid:" + payload->child(1)->normalizedGuid();
    }
    const TextNode* code = payload->child(0);
    if (code != nullptr && code->isInteger()) {
        const int value = toInt(code->toInteger());
        for (const auto* style = platformStyleNames();
             style->second != nullptr; ++style) {
            if (style->first == value) {
                return std::u16string(u"style:") + style->second;
            }
        }
    }
    return {};
}

std::u16string colorAt(const TextNode& record, std::size_t index) {
    const TextNode* child = record.child(index);
    return child == nullptr ? std::u16string() : colorFromRecord(*child);
}

// ------------------------------------------------ шрифт и сочетание клавиш ---

/// Имя клавиши по коду записи: буквы, цифры, F1..F24, Enter, Esc, Tab, Space,
/// Home, End, Left, Up, Right, Down (замер 8.3.27, ADR-0186).  Пусто —
/// клавиша неизвестна.
std::u16string shortcutKeyName(int key) {
    if (key >= 65 && key <= 90) {
        return std::u16string(1, static_cast<char16_t>(u'A' + (key - 65)));
    }
    if (key >= 48 && key <= 57) {
        return std::u16string(1, static_cast<char16_t>(u'0' + (key - 48)));
    }
    if (key >= 112 && key <= 135) {
        const int number = key - 111;
        std::u16string text = u"F";
        if (number >= 10) {
            text.push_back(static_cast<char16_t>(u'0' + number / 10));
        }
        text.push_back(static_cast<char16_t>(u'0' + number % 10));
        return text;
    }
    switch (key) {
    case 13:
        return u"Enter";
    case 27:
        return u"Esc";
    case 9:
        return u"Tab";
    case 32:
        return u"Space";
    case 36:
        return u"Home";
    case 35:
        return u"End";
    case 37:
        return u"Left";
    case 38:
        return u"Up";
    case 39:
        return u"Right";
    case 40:
        return u"Down";
    default:
        return {};
    }
}

/// Сочетание клавиш из записи — `{0, клавиша, модификаторы}`: бит 8 — Ctrl,
/// 4 — Shift, 16 — Alt (ADR-0186).  Пустая строка — сочетания нет.
std::u16string shortcutText(const TextNode& record) {
    if (!record.isList() || record.children.size() < 3) {
        return {};
    }
    const TextNode* keyNode = record.child(1);
    const TextNode* modifiersNode = record.child(2);
    if (keyNode == nullptr || !keyNode->isInteger() || modifiersNode == nullptr ||
        !modifiersNode->isInteger()) {
        return {};
    }
    const int key = toInt(keyNode->toInteger());
    const int modifiers = toInt(modifiersNode->toInteger());
    if (key == 0) {
        return {};
    }
    const std::u16string name = shortcutKeyName(key);
    if (name.empty()) {
        return {};
    }
    std::u16string text;
    if ((modifiers & 8) != 0) {
        text += u"Ctrl+";
    }
    if ((modifiers & 4) != 0) {
        text += u"Shift+";
    }
    if ((modifiers & 16) != 0) {
        text += u"Alt+";
    }
    return text + name;
}

/// Шрифт из записи `{7, режим, …}` — общий для заголовка группы (поле 17,
/// ADR-0186) и `<Font>` элемента (ADR-0187).  Разбор записи живёт в
/// `form_fonts.cpp`: тем же правилом читается шрифт элемента стиля
/// конфигурации, и оба разбора формы должны видеть один кегль (ADR-0232).
bool readFontRecord(const TextNode& record, FontSpec* out) {
    return detail::parseFontRecord(record, out);
}

/// Шрифт заголовка группы: тот же `{7,…}`, что и `<Font>` элемента, но лежит
/// в семнадцатом поле записи группы (ADR-0186).
bool readTitleFont(const TextNode& record, Item* item) {
    FontSpec font;
    if (!readFontRecord(record, &font)) {
        return false;
    }
    item->titleFont = font;
    item->hasTitleFont = true;
    return true;
}

// ------------------------------------------------------------- картинки ----

/// Запись картинки элемента: `{4, <режим>, <значение>, "", -1, -1,
/// <прозрачность>, 0, ""}`.  Режим 0 — картинки нет; значение — `{-N}` у
/// стандартной пиктограммы платформы и `{0,GUID}` у общей картинки
/// конфигурации; прозрачность (LoadTransparent) — седьмое поле.  Форма записи
/// сверена на подменю «Печать», «Отчеты», «Заполнение» и на поле-предупреждении
/// «ОплатаПоставщикамЭтоНекорректныйКонтрагент» формы авансового отчёта.
bool isPictureRecord(const TextNode& node) {
    if (!node.isList() || node.children.size() != 9) {
        return false;
    }
    const TextNode* tag = node.child(0);
    if (tag == nullptr || !tag->isInteger() || toInt(tag->toInteger()) != 4) {
        return false;
    }
    const TextNode* mode = node.child(1);
    if (mode == nullptr || !mode->isInteger()) {
        return false;
    }
    const TextNode* value = node.child(2);
    if (value == nullptr || !value->isList() || value->children.empty()) {
        return false;
    }
    const TextNode* blank = node.child(3);
    if (blank == nullptr || !blank->isScalar() || !blank->scalar().empty()) {
        return false;
    }
    for (const std::size_t index : {std::size_t{4}, std::size_t{5}}) {
        const TextNode* minus = node.child(index);
        if (minus == nullptr || !minus->isInteger() || toInt(minus->toInteger()) != -1) {
            return false;
        }
    }
    return true;
}

std::u16string integerText(std::int64_t value) {
    if (value == 0) {
        return u"0";
    }
    std::u16string digits;
    const bool negative = value < 0;
    std::uint64_t rest = negative ? static_cast<std::uint64_t>(-value)
                                  : static_cast<std::uint64_t>(value);
    while (rest != 0) {
        digits.insert(digits.begin(), static_cast<char16_t>(u'0' + rest % 10));
        rest /= 10;
    }
    return negative ? u"-" + digits : digits;
}

/// Текст картинки из записи: `StdPicture.Print` или
/// `CommonPicture.<GUID>`.  Пустая строка — картинки нет.
std::u16string pictureFromRecord(const TextNode& record) {
    const TextNode* mode = record.child(1);
    if (mode == nullptr || toInt(mode->toInteger()) == 0) {
        return {};
    }
    const TextNode* value = record.child(2);
    if (value == nullptr || !value->isList() || value->children.empty()) {
        return {};
    }
    const TextNode* first = value->child(0);
    if (first == nullptr || !first->isInteger()) {
        return {};
    }
    if (value->children.size() >= 2 && value->child(1)->isGuid()) {
        return u"CommonPicture." + value->child(1)->scalar();
    }
    const int number = toInt(first->toInteger());
    const std::u16string name = standardPictureName(number);
    if (!name.empty()) {
        return u"StdPicture." + name;
    }
    return u"StdPicture#" + integerText(number);
}

/// `Representation` узла картинки (`{7, <картинка>, {0}, 2, N, 0, 0, …}`):
/// 0 — Text, 1 — Picture, 2 — PictureAndText, 3 — значение по умолчанию
/// (`<Representation>` платформа не пишет).  Сверено с выгрузкой той же формы
/// «АвансовыйОтчет» (`Form.xml`, `ФормаДокумента`): «Создать на основании» —
/// `Picture` (1), «Отчеты» — `PictureAndText` (2), «ЭДО», «Печать» и
/// «Заполнение» — тега нет (3, ADR-0207).  Прежняя таблица сдвигала значения на
/// единицу, и подменю читались не теми (ADR-0207).
std::u16string representationText(int code) {
    switch (code) {
    case 0:
        return u"Text";
    case 1:
        return u"Picture";
    case 2:
        return u"PictureAndText";
    default:
        return {};
    }
}

/// Ищет в записи элемента картинку и представление узла, в котором она лежит.
void readPicture(const TextNode& node, Item* item, int depth = 0) {
    if (depth > 3) {
        return;
    }
    const bool wrapper = node.children.size() > 4 && node.child(0) != nullptr &&
                         node.child(0)->isInteger() &&
                         toInt(node.child(0)->toInteger()) == 7;
    for (const TextNode& child : node.children) {
        if (!child.isList() || isItemNode(child)) {
            continue;
        }
        if (isPictureRecord(child)) {
            if (item->picture.empty()) {
                item->picture = pictureFromRecord(child);
                const TextNode* transparent = child.child(6);
                item->pictureTransparent =
                    transparent != nullptr && transparent->isInteger() &&
                    toInt(transparent->toInteger()) == 1;
                if (wrapper) {
                    const TextNode* representation = node.child(4);
                    if (representation != nullptr && representation->isInteger()) {
                        item->buttonRepresentation =
                            representationText(toInt(representation->toInteger()));
                    }
                }
            }
            continue;
        }
        readPicture(child, item, depth + 1);
    }
}

/// Картинка на фиксированном месте узла-поля.  У колонки таблицы две записи
/// картинки: 29-е поле — пиктограмма шапки (`<HeaderPicture>`), 30-е — картинка
/// самой колонки (`<Picture>`).  Сверено с выгрузкой колонки
/// `ОплатаПоставщикамЭтоНекорректныйКонтрагент` формы «АвансовыйОтчет»: там
/// 29-е поле несёт `CommonPicture.СостояниеПроверкиКонтрагента` из
/// `<HeaderPicture>`, а 30-е пусто — тега `<Picture>` у колонки нет (ADR-0215).
/// `readPicture` берёт первую запись и приняла бы шапку за картинку элемента,
/// поэтому роли раздаются по местам записи, а не по порядку.
std::u16string pictureField(const TextNode& node, std::size_t index) {
    const TextNode* record = node.child(index);
    if (record == nullptr || !isPictureRecord(*record)) {
        return {};
    }
    return pictureFromRecord(*record);
}

// ------------------------------------------------------------- геометрия ----

// Размеры и оформление поля лежат в записи макета: ширина и высота — второе
// и третье поля (или третье и четвёртое, если второе — формат значения).
// Цвета текста и фона стоят у поля ввода на 37/38 месте, у надписи — на 8/9,
// у поля-картинки — на 10/11.  Пределы ширины — в блоке limits.
void readFieldGeometry(const TextNode& node, Item* item, int formVersion = 4) {
    std::u16string code;
    const TextNode* layout =
        findFieldLayoutRecord(node, item->fieldKind, &code, formVersion);
    if (layout == nullptr) {
        return;
    }
    const TextNode* second = layout->child(1);
    const std::size_t base = second != nullptr && second->isList() ? 2 : 1;
    // У флажка первое поле записи `{11,…}` — не ширина, а `<ThreeState>`:
    // в форме «Настройка доступности» справочника «Варианты анализа целевых
    // показателей» у колонки «Доступность по подразделениям» с
    // `<ThreeState>true</ThreeState>` стоит 1, у соседних флажков без тега — 0,
    // и `<Width>` нет ни у одной.  Объявленной ширины у флажков в корпусе
    // 2400 форм не встретилось, поэтому размеры у них не читаются вовсе
    // (ADR-0231).
    const bool sizesInLayout = item->fieldKind != FieldKind::CheckBox;
    int width = sizesInLayout ? slotInteger(*layout, base) : -1;
    int height = sizesInLayout ? slotInteger(*layout, base + 1) : -1;
    // У редких видов запись хранит действующие размеры, а не заданные:
    // графсхема, табличный и текстовый документ, диаграмма — 50×10, ползунок
    // и индикатор — высоту 1.  Платформа эти умолчания в Form.xml не пишет.
    if (code == u"13" || code == u"3") {
        if (width == 50) {
            width = -1;
        }
        if (height == 10) {
            height = -1;
        }
    } else if (code == u"1" || code == u"5") {
        // Диаграмма и текстовый документ записаны в базе теми же умолчаниями
        // 50×10: у диаграммы «Диаграмма» формы «Настройка демо-данных» тега
        // `<Width>` в выгрузке нет, а 50 единиц из записи давали полю ширину
        // 650 px вместо раскладочной (ADR-0234).
        if (width == 50) {
            width = -1;
        }
        if (height == 10) {
            height = -1;
        }
    } else if (code == u"4") {
        if (height == 1) {
            height = -1;
        }
    }
    if (width > 0) {
        item->widthUnits = width;
    }
    if (height > 0) {
        item->heightUnits = height;
    }
    if (fieldLayoutHasStretch(code) && width >= 0 && height >= 0) {
        readStretchFlag(slotInteger(*layout, base + 2), &item->horizontalStretch,
                        &item->hasHorizontalStretch);
        readStretchFlag(slotInteger(*layout, base + 3), &item->verticalStretch,
                        &item->hasVerticalStretch);
    }
    if (code == u"36" || code == u"32") {
        const int multiLine = slotInteger(*layout, 8);
        if (multiLine == 0 || multiLine == 1) {
            item->multiLine = multiLine == 1;
        }
        // Кнопки поля: выбор (12), очистка, переход (15) и список (47).
        // Значение 2 — умолчание, платформа тег не пишет.
        const int choice = slotInteger(*layout, 12);
        if (choice == 0 || choice == 1) {
            item->choiceButton = choice == 1;
        }
        const int open = slotInteger(*layout, 15);
        if (open == 0 || open == 1) {
            item->openButton = static_cast<std::int8_t>(open);
        }
        const int dropList = slotInteger(*layout, 47);
        if (dropList == 0 || dropList == 1) {
            item->dropListButton = static_cast<std::int8_t>(dropList);
        }
        const int textEdit = slotInteger(*layout, 41);
        if (textEdit == 0 || textEdit == 1) {
            item->textEdit = textEdit == 1;
        }
        item->listChoiceMode = slotInteger(*layout, 19) == 1;
        item->textColor = colorAt(*layout, 37);
        item->backColor = colorAt(*layout, 38);
    } else if (code == u"11" || code == u"6") {
        item->textColor = colorAt(*layout, 8);
        item->backColor = colorAt(*layout, 9);
        // `<Hiperlink>true</Hiperlink>` поля-надписи: седьмое поле записи
        // макета `{11,…}`.  Сверено с Form.xml: «Состояние ЭДО» и «Основание»
        // — ссылки (1), «Строка исправление» с `TitleLocation=None` — нет (0).
        if (code == u"11") {
            item->hyperlink = slotInteger(*layout, 7) == 1;
        }
    } else if (code == u"10") {
        item->textColor = colorAt(*layout, 10);
        item->backColor = colorAt(*layout, 11);
        item->hyperlink = slotInteger(*layout, 8) == 1;
    }
    const int limits = fieldLimitsBlockStart(item->fieldKind, code);
    if (limits >= 0) {
        // `AutoMaxWidth` платформа пишет только значением false: единица —
        // умолчание, и в Form.xml тега тогда нет.
        if (slotInteger(*layout, limits) == 0) {
            item->hasAutoMaxWidth = true;
            item->autoMaxWidth = false;
        }
        const int maxWidth = slotInteger(*layout, limits + 1);
        if (maxWidth > 0) {
            item->hasMaxWidth = true;
            item->maxWidthUnits = maxWidth;
        }
    }
}

/// Положение `<Font>` в узле расположения по виду поля: замер 8.3.27
/// (ADR-0187 — поле ввода, ADR-0188 — остальные виды).  Код узла расположения
/// вид поля не различает (у надписи и флажка общий код 11), поэтому место
/// шрифта задаётся видом: поле ввода — 40, надпись — 10, флажок — 7,
/// поле-картинка — 12, календарь — 10.
std::size_t fieldFontSlot(FieldKind kind, std::u16string_view code) {
    switch (kind) {
    case FieldKind::Input:
        return code == u"36" ? 40 : kNoIndex;
    case FieldKind::Label:
        return code == u"11" ? 10 : kNoIndex;
    case FieldKind::CheckBox:
        return code == u"11" ? 7 : kNoIndex;
    case FieldKind::Picture:
        return code == u"10" ? 12 : kNoIndex;
    case FieldKind::Calendar:
        return code == u"6" ? 10 : kNoIndex;
    default:
        return kNoIndex;
    }
}

/// Шрифт элемента `<Font>` лежит в разных местах записи (замер 8.3.27,
/// ADR-0187 и ADR-0188): у поля — в узле расположения на месте, которое знает
/// вид поля, у кнопки — двадцать второе поле записи, у надписи (вид 12) —
/// пятнадцатое.  У группы, страницы и таблицы место не измерено, поэтому
/// шрифт не читается и элемент наследует шрифт родителя.
void readItemFont(const TextNode& node, Item* item, int formVersion = 4) {
    if (isFieldCode(item->typeCode)) {
        // Шрифт заголовка поля (`<TitleFont>`) лежит в тридцать втором поле
        // записи: у «Суммы оплаты» и «Суммы оплаты в баллах» формы «Оплата
        // бонусными баллами» `<TitleFont ref="sys:DefaultGUIFont" height="9"
        // bold="true"/>` даёт `{7,1,62,{0},90,700,…}` (ADR-0233).  У группы
        // шрифт заголовка стоит в одиннадцатом поле после имени, поэтому общее
        // правило не подходит; запись проверяется по первому полю `7`.
        if (const TextNode* titleFont = node.child(32);
            titleFont != nullptr && titleFont->isList() && !titleFont->children.empty() &&
            titleFont->child(0)->isInteger() &&
            toInt(titleFont->child(0)->toInteger()) == 7) {
            readTitleFont(*titleFont, item);
        }
        std::u16string code;
        const TextNode* layout =
            findFieldLayoutRecord(node, item->fieldKind, &code, formVersion);
        if (layout == nullptr) {
            return;
        }
        const std::size_t index = fieldFontSlot(item->fieldKind, code);
        if (index == kNoIndex) {
            return;
        }
        if (const TextNode* font = layout->child(index); font != nullptr) {
            readFontRecord(*font, &item->font);
        }
        return;
    }
    std::size_t index = kNoIndex;
    if (isButtonCode(item->typeCode, formVersion)) {
        index = 22;
    } else if (item->typeCode == 12) {
        index = 15;
    }
    if (index == kNoIndex) {
        return;
    }
    if (const TextNode* font = node.child(index); font != nullptr) {
        readFontRecord(*font, &item->font);
    }
}

// Ширина, высота и растяжение группы — через шесть..девять полей после имени
// (сверено с Form.xml на группах «Авансового отчёта»).
void readGroupGeometry(const TextNode& node, std::size_t nameIndex, Item* item) {
    if (nameIndex == kNoIndex) {
        return;
    }
    const int width = integerChild(node, nameIndex + 6);
    if (width > 0) {
        item->widthUnits = width;
    }
    const int height = integerChild(node, nameIndex + 7);
    if (height > 0) {
        item->heightUnits = height;
    }
    readStretchFlag(integerChild(node, nameIndex + 8), &item->horizontalStretch,
                    &item->hasHorizontalStretch);
    readStretchFlag(integerChild(node, nameIndex + 9), &item->verticalStretch,
                    &item->hasVerticalStretch);
}

// Таблица: ширина и высота — через 14 и 15 полей после имени, растяжение —
// через 16 и 17 и только когда заданы оба размера (платформа пишет его только
// тогда, когда размер задан разработчиком).
void readTableGeometry(const TextNode& node, std::size_t nameIndex, Item* item) {
    if (nameIndex == kNoIndex) {
        return;
    }
    const int width = integerChild(node, nameIndex + 14);
    if (width > 0) {
        item->widthUnits = width;
    }
    const int height = integerChild(node, nameIndex + 15);
    if (height > 0) {
        item->heightUnits = height;
    }
    if (item->widthUnits > 0 && item->heightUnits > 0) {
        readStretchFlag(integerChild(node, nameIndex + 16), &item->horizontalStretch,
                        &item->hasHorizontalStretch);
        readStretchFlag(integerChild(node, nameIndex + 17), &item->verticalStretch,
                        &item->hasVerticalStretch);
    }
}

// Декорация: ширина и высота — через четыре и пять полей после имени,
// растяжение — через шесть и семь.
void readDecorationGeometry(const TextNode& node, std::size_t nameIndex, Item* item) {
    if (nameIndex == kNoIndex) {
        return;
    }
    const int width = integerChild(node, nameIndex + 4);
    if (width > 0) {
        item->widthUnits = width;
    }
    const int height = integerChild(node, nameIndex + 5);
    if (height > 0) {
        item->heightUnits = height;
    }
    readStretchFlag(integerChild(node, nameIndex + 6), &item->horizontalStretch,
                    &item->hasHorizontalStretch);
    readStretchFlag(integerChild(node, nameIndex + 7), &item->verticalStretch,
                    &item->hasVerticalStretch);
}

// Выравнивание элемента внутри родителя (GroupHorizontalAlign и
// GroupVerticalAlign) записано в «хвосте» записи элемента: необязательные
// вложенные записи (контекстное меню, расширенная подсказка) его не сдвигают.
// Смещения с конца: у группы — 3 и 2, у декорации — 4 и 3, у поля — 6 и 5,
// у поля с кодом 35 — третье с конца (вертикального в корпусе не встретилось).
// У кнопки «хвост» занят подсказкой и служебными полями, поэтому её пара
// читается от имени (см. ниже).
// 0 — Left/Top, 1 — Center, 2 — Right/Bottom, 3 — Auto (тег не пишется).
//
// У декорации «хвост» положения не хранит: у всех декораций корпуса
// четвертое и третье с конца поля равны 3 (Auto), и положения терялись —
// «ДекорацияТире» («Книга покупок») растягивалась на всю строку вместо
// центрирования в ней.  Положение декорации-надписи лежит отдельным блоком из
// девяти полей с первым 5: третье поле блока — горизонтальное, четвёртое —
// вертикальное (замер ADR-0234 по четырём формам: Center/Center — 1/1,
// Bottom — 2, Top — 0, Right — 2, Auto — 3, тега нет — 3).  У
// декорации-картинки на том же месте блок из тринадцати полей с первым 4, и
// третье/четвёртое поля там к положению не относятся.
const TextNode* decorationAlignBlock(const TextNode& node) {
    for (const TextNode& child : node.children) {
        if (!child.isList() || child.children.size() != 9) {
            continue;
        }
        const TextNode* first = child.child(0);
        if (first != nullptr && first->isInteger() &&
            first->toInteger() == static_cast<std::int64_t>(5)) {
            return &child;
        }
    }
    return nullptr;
}

void readElementAlignment(const TextNode& node, std::size_t nameIndex, Item* item,
                          int formVersion = 4) {
    int horizontalFromEnd = -1;
    int verticalFromEnd = -1;
    if (isGroupCode(item->typeCode, formVersion)) {
        horizontalFromEnd = 3;
        verticalFromEnd = 2;
    } else if (isDecorationCode(item->typeCode)) {
        horizontalFromEnd = 4;
        verticalFromEnd = 3;
        if (const TextNode* block = decorationAlignBlock(node)) {
            const int horizontal = slotInteger(*block, 2);
            if (horizontal >= 0 && horizontal <= 2) {
                item->groupHorizontalAlign = horizontal;
            }
            const int vertical = slotInteger(*block, 3);
            if (vertical >= 0 && vertical <= 2) {
                item->groupVerticalAlign = vertical;
                item->verticalAlign = vertical;
            }
            return;
        }
    } else if (item->typeCode == 35) {
        horizontalFromEnd = 3;
    } else if (item->typeCode == 37) {
        horizontalFromEnd = 6;
        verticalFromEnd = 5;
    } else if (isButtonCode(item->typeCode, formVersion) && nameIndex != kNoIndex) {
        // У кнопки оба поля стоят не в «хвосте», а на фиксированных местах:
        // горизонтальное — через тридцать шесть полей после имени,
        // вертикальное — через тридцать семь.  Сверено с выгрузкой: кнопки
        // «Подписка», «Настроить учётные записи…» и «Настроить отправку SMS»
        // с `<GroupHorizontalAlign>Right</GroupHorizontalAlign>` дают 2, все
        // остальные кнопки — 3 (Auto, тег не пишется).
        const int horizontal = integerChild(node, nameIndex + 36);
        const int vertical = integerChild(node, nameIndex + 37);
        if (horizontal >= 0 && horizontal <= 2) {
            item->groupHorizontalAlign = horizontal;
        }
        if (vertical >= 0 && vertical <= 2) {
            item->groupVerticalAlign = vertical;
            item->verticalAlign = vertical;
        }
        return;
    } else {
        return;
    }
    const int count = static_cast<int>(node.children.size());
    // У некоторых полей запись заканчивается вложенной записью и её признаком —
    // они не входят в «хвост», поэтому смещение сдвигается на два слота.
    int shift = 0;
    if (count >= 2) {
        const TextNode* beforeLast = node.child(static_cast<std::size_t>(count - 2));
        if (beforeLast != nullptr && beforeLast->isList()) {
            shift = 2;
        }
    }
    const auto tailCode = [&node, count, shift](int fromEnd) {
        if (fromEnd <= 0) {
            return -1;
        }
        const int index = count - shift - fromEnd;
        if (index < 0) {
            return -1;
        }
        const TextNode* slot = node.child(static_cast<std::size_t>(index));
        return slot != nullptr && slot->isInteger() ? toInt(slot->toInteger()) : -1;
    };
    const int horizontal = tailCode(horizontalFromEnd);
    const int vertical = tailCode(verticalFromEnd);
    if (horizontal >= 0 && horizontal <= 2) {
        item->groupHorizontalAlign = horizontal;
    }
    if (vertical >= 0 && vertical <= 2) {
        item->groupVerticalAlign = vertical;
        item->verticalAlign = vertical;
    }
}

/// GUID коллекции дополнительных колонок таблицы формы.  Вычисляемые
/// колонки таблицы (`<AdditionalColumns table="Объект.Услуги">`) объявлены в
/// самой форме, а не в метаданных, поэтому путь адресует их парой
/// `{номер колонки, GUID коллекции}`: номер — это `<Column id>`, имя —
/// `<Column name>`.  Замер двух форм УТ 11.5.22 («АвансовыйОтчет»,
/// «АктВыполненныхРабот»): у всех таких ссылок GUID один и тот же (ADR-0219).
constexpr std::u16string_view kAdditionalColumnsGuid =
    u"5bdad865-f2c5-434b-8041-ba4aad3b6687";

/// Номер поля-итога в записи пути: `{101000000, GUID колонки}` — выгрузка
/// пишет такую колонку как `Total<Имя колонки>` (`Объект.Товары.TotalСумма`,
/// `Объект.Товары.TotalСуммаПоДокументу`).
constexpr std::u16string_view kTotalSegmentCode = u"101000000";

/// Приставка отрезка дополнительной колонки: `Объект.<ТЧ>.#<номер>` до
/// подстановки имени в `resolvePathMarkers`.
constexpr std::u16string_view kAdditionalColumnMark = u"#";

/// Приставка отрезка итога колонки: `Объект.<ТЧ>.@<GUID колонки>` до
/// подстановки имени в `applyObjectInfo`.
constexpr std::u16string_view kTotalSegmentMark = u"@";

/// Код «число строк табличной части» в двоичном пути: выгрузка пишет его
/// `RowsCount` (`<TitleDataPath>Объект.ПрочиеРасходы.RowsCount</TitleDataPath>`
/// — страница «Расходы» авансового отчёта, замер 8.3.27, ADR-0233).
constexpr int kRowsCountCode = 100000000;

/// Имя одного отрезка двоичного пути: `{0,guid}` — реквизит объекта по UUID,
/// `{1,0,guid}` — вложенный реквизит, `{-2}` — стандартный реквизит (номер
/// строки табличной части), `{12}` — номер реквизита формы.  Пустая строка —
/// отрезок записан не ссылкой на метаданные.
std::u16string pathSegmentName(const TextNode& record) {
    if (!record.isList() || record.children.empty()) {
        return {};
    }
    const std::u16string first = record.children[0].scalar();
    // `{номер, guid}` — ссылка на реквизит метаданных.  Номер бывает не только
    // 0: у колонок одной таблицы формы «АвансовыйОтчет» УТ 11.5.22 встретились
    // 0, 1, 2, 4, 5, 6 — это вид реквизита в записи, а не часть имени.  Пара с
    // GUID коллекции дополнительных колонок значением GUID не является: имя
    // такой колонки лежит в самой форме (`resolvePathMarkers`), поэтому
    // отрезок помечается номером колонки (ADR-0219).
    if (record.children.size() == 2 && record.children[1].isGuid()) {
        if (record.children[1].scalar() == kAdditionalColumnsGuid) {
            return std::u16string(kAdditionalColumnMark) + first;
        }
        if (first == kTotalSegmentCode) {
            return std::u16string(kTotalSegmentMark) + record.children[1].scalar();
        }
        return record.children[1].scalar();
    }
    if (first == u"1" && record.children.size() > 2 && record.children[2].isGuid()) {
        return record.children[2].scalar();
    }
    // `{2,0,guid}` — табличная часть объекта: так её адресует `<TitleDataPath>`
    // страницы (`{3,{1},{2,0,guid ТЧ},{100000000}}` — `Объект.Расходы.RowsCount`
    // авансового отчёта).  Имя подставляет `applyObjectInfo` по GUID, как у
    // DataPath (ADR-0233).
    if (first == u"2" && record.children.size() == 3 && record.children[2].isGuid() &&
        record.children[1].isInteger() && toInt(record.children[1].toInteger()) == 0) {
        return record.children[2].scalar();
    }
    if (first.starts_with(u'-') && record.children.size() == 1) {
        return first;
    }
    // `{100000000}` — число строк табличной части: выгрузка пишет это поле
    // `RowsCount` (`<TitleDataPath>Объект.ПрочиеРасходы.RowsCount</TitleDataPath>`
    // — страница «Расходы» авансового отчёта, ADR-0233).
    if (record.children.size() == 1 && record.children[0].isInteger() &&
        toInt(record.children[0].toInteger()) == kRowsCountCode) {
        return u"RowsCount";
    }
    // `{номер}` — колонка реквизита-таблицы значений: имя колонки знает
    // реквизит формы (`Items.<таблица>.CurrentData.#<номер>`), поэтому отрезок
    // помечается номером и собирается в `resolvePathMarkers` (ADR-0219).
    if (record.children.size() == 1 && record.children[0].isInteger()) {
        return std::u16string(kAdditionalColumnMark) + first;
    }
    return {};
}

/// GUID стандартного поля «Компоновщик настроек» объекта отчёта в двоичном
/// пути: `{4,{1},{0,b9754f01-…},{0},{1}}`.  Выгрузка пишет такое поле
/// английским именем (`Отчет.SettingsComposer.Settings.Filter`), а следующие
/// отрезки — номерами свойств типов компоновки данных.  GUID снят с форм
/// «Форма отчёта» отчёта «Наличие счетов фактур» и «Форма настроек» отчёта
/// «Контактная информация» УТ 11.5.22 — в обеих он один и тот же (ADR-0229).
constexpr std::u16string_view kReportSettingsComposerGuid =
    u"b9754f01-29e9-11d6-a3c7-0050bae0a776";

/// Номер из отрезка пути вида `{12}`: -1 — отрезок записан не одним числом.
int barePathCode(const TextNode& record) {
    if (!record.isList() || record.children.size() != 1 ||
        !record.children[0].isInteger()) {
        return -1;
    }
    return toInt(record.children[0].toInteger());
}

/// Поля «Настроек» компоновщика (`dcsset:DataCompositionSettings`):
/// `Settings.Filter` — 1, `Settings.Order` — 3,
/// `Settings.ConditionalAppearance` — 4.  Номера сняты с тех же двух форм:
/// `{4,{1},{0,guid},{0},{1}}` → `…Settings.Filter`,
/// `{…,{0},{3}}` → `…Settings.Order`, `{…,{0},{4}}` →
/// `…Settings.ConditionalAppearance` (ADR-0229).
const char16_t* settingsFieldName(int code) {
    switch (code) {
    case 1:
        return u"Filter";
    case 3:
        return u"Order";
    case 4:
        return u"ConditionalAppearance";
    }
    return nullptr;
}

/// Поля элемента отбора (`dcsset:FilterItem`).
const char16_t* filterItemFieldName(int code) {
    switch (code) {
    case 0:
        // «Доступные поля отбора»: элемент «Форма настроек» отчёта
        // «Контактная информация» УТ 11.5.22 адресует их нулём —
        // `{5,{1},{0,guid},{0},{1},{0}}` против `…Filter.FilterAvailableFields`
        // в выгрузке (ADR-0229).
        return u"FilterAvailableFields";
    case 10000:
        return u"Use";
    case 10002:
        return u"LeftValue";
    case 10003:
        return u"ComparisonType";
    case 10005:
        return u"RightValue";
    case 10006:
        return u"Date";
    case 10007:
        return u"GroupType";
    case 10010:
        return u"Presentation";
    }
    return nullptr;
}

/// Поля элемента порядка (`dcsset:OrderItem`).
const char16_t* orderItemFieldName(int code) {
    switch (code) {
    case 10000:
        return u"Use";
    case 10002:
        return u"Field";
    case 10003:
        return u"OrderType";
    }
    return nullptr;
}

/// Поля элемента условного оформления (`dcsset:ConditionalAppearanceItem`).
const char16_t* appearanceItemFieldName(int code) {
    switch (code) {
    case 10000:
        return u"Use";
    case 10001:
        return u"Appearance";
    case 10002:
        return u"Filter";
    case 10003:
        return u"Fields";
    case 10004:
        return u"Presentation";
    }
    return nullptr;
}

/// Номера свойств компоновщика настроек, начиная с отрезка `first`: уровень
/// говорит, поля какого типа названы следующим числом.  Неизмеренный номер
/// обрывает путь — лучше пустой путь, чем выдуманное имя (ADR-0229).
bool appendSettingsCodes(const TextNode& node, std::size_t first, std::u16string* path) {
    // 0 — компоновщик, 1 — настройки, 2 — отбор, 3 — порядок, 4 — оформление.
    int level = 0;
    for (std::size_t i = first; i < node.children.size(); ++i) {
        const int code = barePathCode(node.children[i]);
        if (code < 0) {
            return false;
        }
        const char16_t* name = nullptr;
        switch (level) {
        case 0:
            name = code == 0 ? u"Settings" : nullptr;
            level = code == 0 ? 1 : -1;
            break;
        case 1:
            name = settingsFieldName(code);
            level = code == 1 ? 2 : code == 3 ? 3 : code == 4 ? 4 : -1;
            break;
        case 2:
            name = filterItemFieldName(code);
            level = -1;
            break;
        case 3:
            name = orderItemFieldName(code);
            level = -1;
            break;
        case 4:
            name = appearanceItemFieldName(code);
            level = -1;
            break;
        default:
            return false;
        }
        if (name == nullptr) {
            return false;
        }
        *path += u"." + std::u16string(name);
    }
    return true;
}

/// Путь через компоновщик настроек отчёта: `{3,{1},{0,guid},{0},{1}}` —
/// `SettingsComposer.Settings.Filter`, `{5,…}` добавляет поле элемента
/// (`…Filter.LeftValue`).
std::u16string settingsComposerPath(const TextNode& node) {
    if (node.children.size() < 4) {
        return {};
    }
    const TextNode& root = node.children[1];
    const TextNode& composer = node.children[2];
    if (barePathCode(root) != 1) {
        return {};
    }
    if (!composer.isList() || composer.children.size() != 2 ||
        !composer.children[1].isGuid() ||
        composer.children[1].scalar() != kReportSettingsComposerGuid) {
        return {};
    }
    std::u16string path = u"SettingsComposer";
    if (!appendSettingsCodes(node, 3, &path)) {
        return {};
    }
    return path;
}

/// Корень пути, адресованный номером реквизита формы: `#attr3` — реквизит
/// №3.  Так записан путь поля компоновщика настроек, объявленного реквизитом
/// формы: `{3,{3},{0},{1}}` — `КомпоновщикНастроек.Settings.Filter`, тогда как
/// у отчёта тот же компоновщик — стандартное поле объекта (`{0,guid}`).
/// Номер реквизита заменяется именем отдельным проходом, когда раздел
/// реквизитов уже прочитан (ADR-0229).
constexpr std::u16string_view kFormAttributeRootMark = u"#attr";

std::u16string formAttributeSettingsPath(const TextNode& node) {
    if (node.children.size() < 3) {
        return {};
    }
    const int attributeId = barePathCode(node.children[1]);
    // `{1}` — главный реквизит формы (`Объект`), а не номер реквизита формы:
    // такие пути собираются как обычно (`Объект.<ТЧ>.<колонка>`).
    if (attributeId <= 1) {
        return {};
    }
    std::u16string path = std::u16string(kFormAttributeRootMark) + integerText(attributeId);
    if (!appendSettingsCodes(node, 2, &path)) {
        return {};
    }
    return path;
}

std::u16string binaryDataPath(const TextNode& node) {
    if (!node.isList() || node.children.size() < 3) {
        return {};
    }
    const std::u16string kind = node.children[0].scalar();
    if (kind == u"2") {
        const TextNode& leaf = node.children[2];
        if (!leaf.isList() || leaf.children.empty()) {
            return {};
        }
        // Поле, привязанное к текущей строке таблицы:
        // `{2,{номер элемента,GUID коллекции},{поле}}` — выгрузка пишет его
        // `Items.<таблица>.CurrentData.<поле>`.  Номер элемента заменяется
        // именем в `resolvePathMarkers`, номер колонки реквизита-таблицы
        // значений — там же, имя поля по GUID — при загрузке описания объекта
        // (`applyObjectInfo`, ADR-0219).
        const TextNode& source = node.children[1];
        if (source.isList() && source.children.size() == 2 &&
            source.children[0].isInteger() && source.children[1].isGuid()) {
            const std::u16string field = pathSegmentName(leaf);
            if (field.empty()) {
                return {};
            }
            return u"Items.#" +
                   integerText(toInt(source.children[0].toInteger())) +
                   u".CurrentData." + field;
        }
        const std::u16string first = leaf.children[0].scalar();
        // Стандартный реквизит объекта записан отрицательным кодом, а код
        // считает позицию реквизита в списке вида объекта: у документа `-5` —
        // ссылка (`Ref`), у справочника — владелец (`Owner`), а ссылка
        // справочника — `-8`.  Вид объекта при разборе записи ещё не известен
        // (его передаёт вызывающий), поэтому код переносится в путь как есть и
        // раскрывается проходом `resolveStandardObjectSegments` — иначе имя
        // приходилось бы угадывать и путь врал бы у одного из видов
        // (ADR-0166, ADR-0226).
        if (first.starts_with(u'-') && leaf.children.size() == 1 &&
            leaf.children[0].isInteger()) {
            return u"Объект." + first;
        }
        // `{номер}` — поле реквизита формы или колонка таблицы значений: путь
        // собирается из номера позже (`linkDynamicListColumns`), поэтому
        // разбор пути оставляет его пустым и заполняет `parsePathIds`.
        if (leaf.children.size() == 1 && leaf.children[0].isInteger()) {
            return {};
        }
        const std::u16string segment = pathSegmentName(leaf);
        return segment.empty() ? std::u16string() : u"Объект." + segment;
    }
    // Отрезки табличной части: `{3,{1},{0,guid ТЧ},{поле колонки}}` — два
    // отрезка, `{4,{1},{0,guid ТЧ},{0,guid колонки},{вложенный реквизит}}` —
    // три (поле ссылочного реквизита: `Объект.Услуги.Номенклатура.Code`).
    // У стандартной колонки поле — `{-2}` (номер строки).  Метрика снята по
    // формам «АвансовыйОтчет» и «АктВыполненныхРабот» УТ 11.5.22.
    if (node.children.size() > 3) {
        const std::u16string composer = settingsComposerPath(node);
        if (!composer.empty()) {
            return u"Объект." + composer;
        }
        // Компоновщик настроек, объявленный реквизитом формы: корень пути —
        // номер реквизита (`#attr3`), имя подставит проход
        // `resolveFormAttributeRoots` (ADR-0229).
        const std::u16string attributePath = formAttributeSettingsPath(node);
        if (!attributePath.empty()) {
            return attributePath;
        }
    }
    if ((kind == u"3" || kind == u"4") && node.children.size() > 3) {
        const std::u16string section = pathSegmentName(node.children[2]);
        const std::u16string column = pathSegmentName(node.children[3]);
        if (section.empty() || column.empty()) {
            return {};
        }
        std::u16string path = u"Объект." + section + u"." + column;
        if (kind == u"4" && node.children.size() > 4) {
            const std::u16string nested = pathSegmentName(node.children[4]);
            if (nested.empty()) {
                return {};
            }
            path += u"." + nested;
        }
        return path;
    }
    return {};
}

/// Номер из записи пути: `{12}` — номер реквизита или колонки; -1 — запись
/// другого вида (например, `{0,guid}` — реквизит объекта по UUID).
int pathRecordId(const TextNode* record) {
    if (record == nullptr || !record->isList() || record->children.size() != 1) {
        return -1;
    }
    const TextNode* value = record->child(0);
    if (value == nullptr || !value->isInteger()) {
        return -1;
    }
    return toInt(value->toInteger());
}

/// `<TitleDataPath>` в узле расположения: `{1,{<номер>}}` — заголовок берётся
/// из реквизита формы с этим номером.  Место зависит от вида контейнера: у
/// обычной группы это пятое поле блока `{29,…}` («СтраницаБанк» формы
/// «Банковские счета контрагентов» → реквизит «ЗаголовокСтраницаБанк»), у
/// страницы — четвёртое поле блока `{18,…}` (страница «Закупки» авансового
/// отчёта → «ЧислоДокументовЗакупки»).  Номер раскрывается именем в
/// `resolveFormAttributeRoots` (ADR-0233).
void readTitleDataPath(const TextNode& layout, std::size_t index, Item* item) {
    const TextNode* titlePath = layout.child(index);
    if (titlePath == nullptr || !titlePath->isList() || titlePath->children.empty()) {
        return;
    }
    // `{1,{<номер>}}` — реквизит формы: путь собирается маркером и получает имя
    // в `resolveFormAttributeRoots`.  Любая другая запись — путь по объекту
    // (`{3,{1},{2,0,guid ТЧ},{100000000}}` = `Объект.<ТЧ>.RowsCount`): его
    // собирает `binaryDataPath`, как у DataPath поля.
    const TextNode* kind = titlePath->child(0);
    if (kind != nullptr && kind->isInteger() && toInt(kind->toInteger()) == 1) {
        if (titlePath->children.size() < 2) {
            return;
        }
        const int number = pathRecordId(titlePath->child(1));
        if (number > 0) {
            item->titleDataPath = std::u16string(kFormAttributeRootMark) +
                                  integerText(number);
        }
        return;
    }
    const std::u16string path = binaryDataPath(*titlePath);
    if (!path.empty()) {
        item->titleDataPath = path;
    }
}

/// Номер из ссылки на объект формы: `{12, GUID}` — команда формы (кнопка
/// хранит не имя команды, а ссылку); -1 — ссылка другого вида.
int referenceId(const TextNode* record) {
    if (record == nullptr || !record->isList() || record->children.empty()) {
        return -1;
    }
    const TextNode* value = record->child(0);
    if (value == nullptr || !value->isInteger()) {
        return -1;
    }
    return toInt(value->toInteger());
}

/// Номера реквизита формы и колонки таблицы значений из двоичного DataPath:
/// `{1,{12}}` — поле реквизита формы, `{2,{16},{52}}` — колонка таблицы
/// (16 — реквизит-таблица значений, 52 — колонка).  Ссылку на реквизит
/// объекта (`{2,{1},{0,guid}}`) разбирает binaryDataPath: там подпись ищется
/// по UUID, а номера не нужны.
void parsePathIds(const TextNode& node, Item* item) {
    if (!node.isList() || node.children.size() < 2) {
        return;
    }
    const TextNode* head = node.child(0);
    if (head == nullptr || !head->isInteger()) {
        return;
    }
    const int kind = toInt(head->toInteger());
    if (kind == 1) {
        item->attributeId = pathRecordId(node.child(1));
    } else if (kind == 2) {
        item->attributeId = pathRecordId(node.child(1));
        item->columnId = pathRecordId(node.child(2));
    }
}

/// GUID встроенного типа «Динамический список» в двоичной записи формы:
/// реквизит, у которого XML-выгрузка объявляет `<v8:Type>cfg:DynamicList</v8:Type>`,
/// записан ссылкой `{"Pattern",{"#",65abad24-838b-4987-8b35-ed9e2bd4d9c8}}`.
/// Замер трёх форм списка УТ 11.5.22 — форма списка авансовых отчётов,
/// расходных кассовых ордеров и справочника валют; в каждой записи GUID стоит
/// ровно один раз (ADR-0206).
constexpr std::u16string_view kDynamicListTypeGuid =
    u"65abad24-838b-4987-8b35-ed9e2bd4d9c8";

/// GUID встроенного типа «Стандартный период» (`v8:StandardPeriod` выгрузки):
/// реквизит формы с таким типом записан ссылкой
/// `{"Pattern",{"#",2fdc88ec-7c9b-43cd-8ba5-873f043bdd88}}`, а его поля —
/// номерами стандартных реквизитов периода.  Замер трёх форм УТ 11.5.22
/// (подбор документов оснований «Акта о расхождениях после перемещения»,
/// рабочее место таможенной декларации, выбор документов установки цен) —
/// число и GUID одинаковы (ADR-0220).
constexpr std::u16string_view kStandardPeriodTypeGuid =
    u"2fdc88ec-7c9b-43cd-8ba5-873f043bdd88";

/// GUID встроенного типа «Компоновщик настроек» (`dcsset:SettingsComposer`
/// выгрузки): реквизит формы такого типа записан ссылкой
/// `{"Pattern",{"#",cab0d12b-…}}`, а поля адресуются номерами.  GUID снят с
/// реквизита «КомпоновщикНастроек» формы «Настройка отборов»
/// (`ВариантыАнализаЦелевыхПоказателей`) УТ 11.5.22 (ADR-0227).
constexpr std::u16string_view kSettingsComposerTypeGuid =
    u"cab0d12b-3c88-4993-8edc-8c3827cadc7d";

/// GUID встроенного типа «Список значений» (`v8:ValueListType` выгрузки):
/// реквизит формы записан ссылкой `{"Pattern",{"#",4772b3b4-…}}`.  GUID снят с
/// реквизита «СписокВидовДокументов» формы «Выбор видов документов» обработки
/// «Взаимодействие МП ЭПД» УТ 11.5.22 (ADR-0229).
constexpr std::u16string_view kValueListTypeGuid =
    u"4772b3b4-f4a3-49c0-a1a5-8cb5961511a3";

/// Вид значения по записи типа двоичной формы: `{"Pattern",{"N",10,4}}` —
/// число, `{"S"}` — строка неограниченной длины, `{"S",12,1}` — строка с
/// длиной, `{"B"}` — булево, `{"D"}` — дата, `{"#",guid}` — ссылка или
/// определяемый тип (без описания метаданных их не отличить).
///
/// Квалификатор длины отличает ограниченную строку от неограниченной: у поля
/// «Вариант заполнения» обработки «Выгрузка базы товаров ВТСД» запись типа —
/// `{"S"}` без единого квалификатора, а выгрузка описывает его как
/// `xs:string` с `<v8:Length>0</v8:Length>`.  Без этого различия разбор из базы
/// считал поле обычной строкой, рисовал однострочный редактор высотой 25 px, а
/// выгрузка — многострочный 85 px, и раскладка формы расходилась (ADR-0230).
ValueKind typePatternKind(const TextNode* type) {
    if (type == nullptr || !type->isList() || type->children.size() < 2) {
        return ValueKind::Unknown;
    }
    const TextNode* parts = type->child(1);
    if (parts == nullptr || !parts->isList() || parts->children.empty()) {
        return ValueKind::Unknown;
    }
    const TextNode* letter = parts->child(0);
    if (letter == nullptr || !letter->isScalar()) {
        return ValueKind::Unknown;
    }
    const std::u16string code = letter->scalar();
    if (code == u"S") {
        // `{"S"}` — длина не задана, то есть строка неограниченной длины;
        // `{"S",<длина>,<допустимая длина>}` — строка с ограничением.
        return parts->children.size() > 1 ? ValueKind::String
                                          : ValueKind::UnlimitedString;
    }
    if (code == u"N") {
        return ValueKind::Number;
    }
    if (code == u"B") {
        return ValueKind::Boolean;
    }
    if (code == u"D") {
        return ValueKind::Date;
    }
    return ValueKind::Unknown;
}

/// GUID типа из записи `{"#", guid}`: так записан определяемый тип или
/// ссылка.  Имя типа по GUID знает конфигурация, поэтому оно сохраняется и
/// раскрывается позже (applyAttributeTypeNames).
std::u16string typePatternGuid(const TextNode* type) {
    if (type == nullptr || !type->isList() || type->children.size() < 2) {
        return {};
    }
    const TextNode* parts = type->child(1);
    if (parts == nullptr || !parts->isList() || parts->children.size() < 2) {
        return {};
    }
    const TextNode* letter = parts->child(0);
    if (letter == nullptr || !letter->isScalar() || letter->scalar() != u"#") {
        return {};
    }
    const TextNode* guid = parts->child(1);
    if (guid == nullptr || !guid->isGuid()) {
        return {};
    }
    return guid->normalizedGuid();
}

Item parseItem(const TextNode& node, bool column = false, int formVersion = 4) {
    Item item;
    item.typeCode = integerChild(node, 0);

    std::size_t nameIndex = kNoIndex;
    item.name = findName(node, 2, &nameIndex);

    // Код вида группы и дополнения панели (строка поиска, состояние просмотра,
    // управление поиском) записан перед именем.
    if ((isGroupCode(item.typeCode, formVersion) || isAdditionCode(item.typeCode))
        && nameIndex != kNoIndex && nameIndex > 2) {
        item.groupKind = integerChild(node, nameIndex - 1);
    }

    // Номер элемента в записи формы (`.1` = `{номер, GUID коллекции}`): по нему
    // ссылаются источник команд группы кнопок и пути к данным.  В XML-выгрузке
    // номера нет — там свой ключ `id`, поэтому поле заполняется только разбором
    // двоичной формы (замер ADR-0190).
    if (const TextNode* reference = node.child(1);
        reference != nullptr && reference->isList() && !reference->children.empty()) {
        const int binaryId = layoutInteger(*reference, 0);
        if (binaryId >= 0) {
            item.binaryId = binaryId;
        }
    }

    // У полей заголовок и подсказка стоят на фиксированных местах, у
    // остальных видов — первыми двумя локализованными записями после имени.
    item.title = localizedText(node);

    if (isFieldCode(item.typeCode) && nameIndex != kNoIndex) {
        // Сразу после имени — TitleLocation (0 — None, 1 — Auto, 2 — Left,
        // 3 — Top, 4 — Right, 5 — Bottom), через 37 полей — Visible.
        // ShowTitle у поля не выводится из TitleLocation: выгрузка 1228 форм
        // `Documents` УТ 11.5.22 не пишет `<ShowTitle>` ни у одного поля, и
        // платформа показывает заголовок по умолчанию, даже когда он не
        // выводится (`TitleLocation=None`): так записаны надпись «Место
        // хранения» и флажок «ПрочиеРасходыОтклонено» (ADR-0218).  У групп и
        // страниц ShowTitle хранится своим полем блока.
        if (const TextNode* location = node.child(nameIndex + 1)) {
            if (location->isInteger()) {
                const int value = toInt(location->toInteger());
                if (value >= 0 && value <= 5) {
                    item.titleLocation = static_cast<TitleLocation>(value);
                }
            }
        }
        if (const TextNode* visible = node.child(nameIndex + 37)) {
            if (visible->isInteger()) {
                item.visible = visible->toInteger() != 0;
            }
        }
        // Заголовок и подсказка поля стоят на фиксированных местах после
        // TitleLocation: +3 — Title, +4 — ToolTip.  Искать первый
        // локализованный текст по всему узлу нельзя: если заголовка в форме
        // нет, он подставит подсказку.
        item.title.clear();
        if (const TextNode* title = node.child(nameIndex + 3)) {
            item.title = localizedText(*title);
        }
        if (const TextNode* tooltip = node.child(nameIndex + 4)) {
            item.tooltip = localizedText(*tooltip);
        }
        if (const TextNode* path = node.child(nameIndex + 5)) {
            item.dataPath = binaryDataPath(*path);
            // Номера реквизита формы и колонки читаются только из путей вида
            // `{1,{12}}`/`{2,{16},{52}}`: в пути реквизита объекта
            // (`{2,{1},{0,guid}}`) второе число — признак, а не номер.
            if (item.dataPath.empty()) {
                parsePathIds(*path, &item);
            }
        }
        if (const TextNode* enabled = node.child(nameIndex + 7)) {
            if (enabled->isInteger()) {
                item.enabled = enabled->toInteger() != 0;
            }
        }
        if (const TextNode* readOnly = node.child(nameIndex + 8)) {
            if (readOnly->isInteger()) {
                item.readOnly = readOnly->toInteger() != 0;
            }
        }
        // Выравнивание значения поля (`HorizontalAlign`) — семнадцатое поле
        // после имени (двадцать третье в узле): 0 — Left, 1 — Center,
        // 2 — Right, 3 — значение по умолчанию, тег в XML не пишется.  Сверено
        // с Form.xml: «Получено» и «Израсходовано» «Авансового отчёта» — Right
        // (2), «Отклонено», «Номер» и «Статус» — 3; у флажка
        // «РеквизитыДляКонтроляНоменклатурыОтображатьПриСоздании» формы
        // «ВидыНоменклатуры» — Center (1), у «ПрочиеРасходыСпособУчетаНДС» —
        // Left (0).  Без этого суммы в полях 1С оставались прижатыми влево.
        if (const TextNode* align = node.child(nameIndex + 17)) {
            if (align->isInteger()) {
                const int value = toInt(align->toInteger());
                if (value >= 0 && value <= 2) {
                    item.horizontalAlign = value;
                }
            }
        }
    } else if (nameIndex != kNoIndex) {
        // У групп, страниц, декораций, таблиц, кнопок и дополнений панели
        // заголовок и подсказка — две соседние записи сразу после имени.
        // Пустые записи тоже присутствуют, поэтому берём первые две по форме,
        // не заходя во вложенные элементы (контекстное меню, расширенная
        // подсказка) — иначе их тексты попадут в заголовок.
        bool haveTitle = false;
        for (std::size_t i = nameIndex + 1;
             i < node.children.size() && i <= nameIndex + 8; ++i) {
            const TextNode* child = node.child(i);
            if (child == nullptr || isItemNode(*child)) {
                break;
            }
            std::u16string text;
            if (!localizedRecord(*child, &text)) {
                continue;
            }
            if (!haveTitle) {
                item.title = std::move(text);
                haveTitle = true;
            } else {
                item.tooltip = std::move(text);
                break;
            }
        }
    }

    // Кнопка командной панели своей подписи не хранит: сразу после имени идут
    // запись заголовка, флаг и ссылка на команду формы `{номер, GUID}`.
    // Сверено по форме «АвансовыйОтчет»: `.8.0 = 12` — команда
    // «ПровестиИЗакрыть», `.8.0 = 13` — «ЗаписатьДокумент».  Без ссылки
    // кнопки остаются безымянными, и панель не рисуется вовсе.
    if (isButtonCode(item.typeCode, formVersion) && nameIndex != kNoIndex) {
        if (const TextNode* reference = node.child(nameIndex + 3)) {
            item.commandId = referenceId(reference);
            // GUID из той же ссылки отличает команду формы от стандартной:
            // обе записаны парой `{номер, GUID коллекции}` (ADR-0217).
            if (reference->isList() && reference->children.size() > 1 &&
                reference->children[1].isGuid()) {
                item.commandRefGuid = reference->children[1].normalizedGuid();
            }
        }
        // Свойства кнопки стоят сразу после ссылки на команду.  Отображение:
        // 0 — подпись, 1 — пиктограмма, 2 — пиктограмма с подписью, 3 —
        // значение по умолчанию (платформа тег `<Representation>` не пишет и
        // представление выводится из вида стандартной команды).  Сверено с
        // Form.xml формы «АвансовыйОтчет»: «Провести и закрыть» — Text (0),
        // «Записать» и «Провести» — Picture (1), «Проверить контрагентов» и
        // кнопки таблиц — 3.
        switch (integerChild(node, nameIndex + 5)) {
        case 0:
            item.buttonRepresentation = u"Text";
            break;
        case 1:
            item.buttonRepresentation = u"Picture";
            break;
        case 2:
            item.buttonRepresentation = u"PictureAndText";
            break;
        default:
            break;
        }
        // Кнопка по умолчанию: 1С подсвечивает её жёлтым и нажимает по Enter.
        // В XML это `<DefaultButton>true</DefaultButton>` у «Провести и
        // закрыть» (`ФормаПровестиИЗакрыть`) и «Закрыть» формы справочника.
        item.defaultButton = integerChild(node, nameIndex + 6) == 1;
        // Положение в командной панели (`LocationInCommandBar`): 1 — только в
        // дополнительном подменю «Еще» («Проверить контрагентов»), 3 — и на
        // панели, и в «Еще» («Справка»).  0 — по умолчанию на панели.
        switch (integerChild(node, nameIndex + 44)) {
        case 1:
            item.locationInCommandBar = u"InAdditionalSubmenu";
            break;
        case 3:
            item.locationInCommandBar = u"InCommandBarAndInAdditionalSubmenu";
            break;
        default:
            break;
        }
        // Доступность и видимость кнопки — поля 7 и 26 записи.  Поле 7
        // (`<Enabled>`), которое документация формата называла видимостью, —
        // это доступность: у одиннадцати кнопок выгрузки с
        // `<Enabled>false</Enabled>` оно 0, а у скрытой, но доступной кнопки
        // «СписокДокументовЗакупкиЗакупкиСоздатьПДД» — 1.  Видимость хранит
        // поле 26: замер 1228 форм `Documents` УТ 11.5.22 — 103 кнопки с
        // `<Visible>false</Visible>` дали 0, видимые — 1 (ADR-0224).
        const int enabled = integerChild(node, 7);
        if (enabled == 0 || enabled == 1) {
            item.enabled = enabled != 0;
        }
        const int visible = integerChild(node, formVersion == 2 ? 27 : 26);
        if (visible == 0 || visible == 1) {
            item.visible = visible != 0;
        }
        // Ширина кнопки — одиннадцатое поле после имени: `<Width>20</Width>`
        // «Подписки» формы «Новости» и `<Width>3</Width>` «Разбить строку»
        // формы документа дают 16-е поле записи (имя — пятое).  Пределы ширины
        // стоят через двадцать девять полей; без них кнопка с выключенной
        // автомаксимальной шириной оставалась в модели без размера и
        // расходилась с выгрузкой.
        const int width = integerChild(node, nameIndex + 11);
        if (width > 0) {
            item.widthUnits = width;
        }
        readWidthLimits(node, nameIndex + 29, &item);
        // Параметр выполнения команды («Путь к данным» в выгрузке) — поле 4
        // записи кнопки, `.9`: у кнопки общей команды там лежит путь, а не
        // имя команды (`{2,{1},{-5}}` — `Объект.Ref`), у кнопки формы записи
        // со значением 0 нет.  Замер 393 кнопок с `<DataPath>` в выгрузке:
        // путь читается тем же разбором, что у поля, и разрешается теми же
        // проходами — именем таблицы в `resolvePathMarkers` по номеру
        // элемента, именем колонки — в `linkDynamicListColumns` (ADR-0226).
        if (const TextNode* path = node.child(nameIndex + 4)) {
            item.dataPath = binaryDataPath(*path);
            if (item.dataPath.empty()) {
                parsePathIds(*path, &item);
            }
        }
    }

    // Видимость декорации — поле 21: у скрытой надписи, картинки и разделителя
    // оно 0, у видимых 1.  Замер 1228 форм `Documents` УТ 11.5.22: 146
    // декораций с `<Visible>false</Visible>` — 0, 2556 без тега — 1 (ADR-0224).
    if (isDecorationCode(item.typeCode) && nameIndex != kNoIndex) {
        const int visible = integerChild(node, 21);
        if (visible == 0 || visible == 1) {
            item.visible = visible != 0;
        }
    }

    // Вид поля (InputField, LabelField, CheckBoxField, PictureField, ...)
    // лежит целым числом непосредственно перед именем элемента.  Сверено с
    // Form.xml по 583 полям 26 форм: коды 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11,
    // 14, 15, 17, 19, 20 совпали во всех полях без исключений.
    if (isFieldCode(item.typeCode) && nameIndex != kNoIndex && nameIndex >= 2) {
        const TextNode* kind = node.child(nameIndex - 1);
        if (kind != nullptr && kind->isInteger()) {
            item.fieldKindCode = toInt(kind->toInteger());
            item.fieldKind = fieldKindFromCode(item.fieldKindCode);
        }
        // Подписи списка выбора (у переключателей — по одной на элемент).
        readChoiceBlock(node, &item.choiceItems);
        // Размеры, растяжение, пределы ширины и оформление поля — из записи
        // макета {36,…}: двоичная форма не пишет их в отдельный узел.  Читаются
        // после вида поля: его код решает, где в записи стоят пределы размера
        // и цвета (`36` — на 49-м поле, `11` — на 15-м).
        readFieldGeometry(node, &item, formVersion);
    }

    // Шрифт элемента `<Font>` — замер 8.3.27 (ADR-0187).  Читается после вида
    // поля: место записи макета ищется по коду раскладки.
    readItemFont(node, &item, formVersion);

    // Ориентация группы — второй элемент узла макета (1 — горизонтальная).
    // По умолчанию платформа считает обычную группу горизонтальной, поэтому
    // группа без узла макета тоже горизонтальная.
    if (isGroupCode(item.typeCode, formVersion)) {
        if (const TextNode* layout = findLayoutNode(node, formVersion)) {
            item.orientation = layoutInteger(*layout, 1);
            // Режим ориентации группы: 0 — вертикально, 1 — горизонтально,
            // 2 — горизонтально, если помещается (Group в XML не пишется),
            // 3 — всегда горизонтально.
            const int mode = layoutInteger(*layout, 27);
            if (mode >= 0) {
                item.groupMode = mode;
            }
            const int representation = layoutInteger(*layout, 3);
            if (representation >= 0 && representation <= 3) {
                item.representation =
                    static_cast<GroupRepresentation>(representation);
            }
            const int showTitle = layoutInteger(*layout, 4);
            if (showTitle >= 0) {
                item.showTitle = showTitle != 0;
            }
            // Выравнивание содержимого группы: 17-е поле — горизонтальное,
            // 18-е — вертикальное (0 — Left/Top, 1 — Center, 2 — Right/Bottom;
            // 3 — Auto, платформа свойства не пишет).
            const int contentHorizontal = layoutInteger(*layout, 17);
            if (contentHorizontal >= 0 && contentHorizontal <= 2) {
                item.horizontalAlign = contentHorizontal;
            }
            const int contentVertical = layoutInteger(*layout, 18);
            if (contentVertical >= 0 && contentVertical <= 2) {
                item.contentVerticalAlign = contentVertical;
            }
            const int behaviorCode = layoutInteger(*layout, 28);
            const int collapsedSwitch = layoutInteger(*layout, 12);
            // Начальное состояние раскрытия группы (Collapsed) — двенадцатое
            // поле узла макета: 1 — группа свёрнута при открытии формы.
            if (collapsedSwitch == 1) {
                item.collapsed = true;
            }
            // Поведение группы лежит в 29-м поле узла макета: 1 —
            // Collapsible, 2 — PopUp, 3 — Usual.  В старых
            // тестовых/платформенных записях тот же признак встречается в
            // полях 10/11, поэтому для них оставлен совместимый разбор.
            const int behaviorFlag = layoutInteger(*layout, 10);
            const int collapsible = layoutInteger(*layout, 11);
            if (behaviorCode == 1 || collapsible == 1) {
                item.behavior = GroupBehavior::Collapsible;
                item.hasBehavior = true;
            } else if (behaviorCode == 2) {
                item.behavior = GroupBehavior::PopUp;
                item.hasBehavior = true;
            } else if (behaviorCode == 3 || behaviorFlag == 0) {
                item.behavior = GroupBehavior::Usual;
                item.hasBehavior = true;
            }
            // Фон группы лежит в узле макета девятым полем и записан ссылкой
            // на элемент стиля (`style:ИтогиФон`) или абсолютным цветом.
            // У обычной группы это заливка панели итогов.
            item.backColor = colorAt(*layout, 9);
            // Остальные свойства узла расположения обычной группы — замер
            // 8.3.27 (ADR-0185): ширина колонок — 2, представление управления —
            // 11, левое поле — 13, заголовок свёрнутой группы — 14, отступы —
            // 15 и 16, «через интервал» — 19, выравнивание детей — 20.
            // Ноль в отступах и ширине колонок — «не задано», как и в записи
            // платформы.
            const int childItemsWidth = layoutInteger(*layout, 2);
            if (childItemsWidth >= 1 && childItemsWidth <= 5) {
                item.childItemsWidth = childItemsWidth;
            }
            if (layoutInteger(*layout, 11) == 1) {
                item.controlRepresentation = 1;
            }
            const int leftMargin = layoutInteger(*layout, 13);
            if (leftMargin == 0 || leftMargin == 1) {
                item.showLeftMargin = leftMargin;
            }
            const TextNode* collapsedTitle = layout->child(14);
            if (collapsedTitle != nullptr && collapsedTitle->isList()) {
                item.collapsedTitle = localizedText(*collapsedTitle);
            }
            const int horizontalSpacing = layoutInteger(*layout, 15);
            if (horizontalSpacing >= 1 && horizontalSpacing <= 5) {
                item.horizontalSpacing = horizontalSpacing;
            }
            const int verticalSpacing = layoutInteger(*layout, 16);
            if (verticalSpacing >= 1 && verticalSpacing <= 5) {
                item.verticalSpacing = verticalSpacing;
            }
            const int throughAlign = layoutInteger(*layout, 19);
            if (throughAlign >= 0 && throughAlign <= 2) {
                item.throughAlign = throughAlign;
            }
            const int childrenAlign = layoutInteger(*layout, 20);
            if (childrenAlign >= 1 && childrenAlign <= 6 && childrenAlign != 4) {
                item.childrenAlign = childrenAlign;
            }
            // Формат и текущая строка — шестое и двадцать пятое поля узла
            // расположения (замер 8.3.27, ADR-0186).  Путь заголовка (пятое
            // поле) хранится кодом реквизита формы и раскрывается именем
            // отдельным проходом (`resolveFormAttributeRoots`).
            if (const TextNode* format = layout->child(6);
                format != nullptr && format->isList()) {
                item.format = localizedText(*format);
            }
            // `<TitleDataPath>` — пятое поле узла расположения: `{1,{59}}`,
            // где 59 — номер реквизита формы.  Заголовок свёрнутой группы
            // «СтраницаБанк» формы «Банковские счета контрагентов» берётся из
            // реквизита «ЗаголовокСтраницаБанк», и без чтения этого поля
            // группа подписывалась именем («СтраницаБанк» вместо «Заголовок
            // страница банк» — раскладка расходилась на 65 px, ADR-0233).
            readTitleDataPath(*layout, 5, &item);
            const int currentRowUse = layoutInteger(*layout, 25);
            if (currentRowUse >= 0 && currentRowUse <= 2) {
                item.currentRowUse = currentRowUse;
            }
        }
        // Доступность, «только чтение» и цвет текста заголовка стоят до
        // счётчика детей: их смещения постоянны (ADR-0185).  Представление
        // подсказки лежит после пар детей, поэтому считается от их числа.
        if (nameIndex != kNoIndex) {
            // Шрифт заголовка и сочетание клавиш — одиннадцатое и двенадцатое
            // поле после имени (замер 8.3.27, ADR-0186).  Замер ADR-0189
            // показал, что эти положения те же у страницы и группы кнопок:
            // `{7,3,0,1,100}` — «шрифт не задан», `{0,код,модификаторы}` —
            // сочетание клавиш, поэтому читаются у всех трёх видов.
            if (item.groupKind == 4 || item.groupKind == 5 || item.groupKind == 6) {
                if (const TextNode* shortcut = node.child(nameIndex + 12);
                    shortcut != nullptr) {
                    item.shortcut = shortcutText(*shortcut);
                }
            }
            // Шрифт заголовка стоит в том же одиннадцатом поле после имени и
            // у подменю (`<Popup>`, вид 1): «Оформить»/«Выбрать» формы
            // «АктИнвентаризацииСАТУРН» дают `[17]={7,2,60,{-31},400,…}`
            // (`<TitleFont ref="style:NormalTextFont" … underline="true"/>`),
            // а разбор читал его только у видов 4–6 и терял ссылку на стиль
            // (ADR-0233).  Запись проверяется по первому полю `7`: у других
            // видов в этом поле может лежать не шрифт.
            if (const TextNode* font = node.child(nameIndex + 11);
                font != nullptr && font->isList() && !font->children.empty() &&
                font->child(0)->isInteger() &&
                toInt(font->child(0)->toInteger()) == 7) {
                readTitleFont(*font, &item);
            }
        }
        if (nameIndex != kNoIndex) {
            const int enabled = integerChild(node, nameIndex + 4);
            if (enabled == 0 || enabled == 1) {
                item.enabled = enabled != 0;
            }
            const int readOnly = integerChild(node, nameIndex + 5);
            if (readOnly == 0 || readOnly == 1) {
                item.readOnly = readOnly != 0;
            }
            item.textColor = colorAt(node, nameIndex + 10);
        }
        if (formVersion == 2) {
            // В форме версии 2 раскладка группы уже стоит на месте двадцать
            // первого поля, а пары «GUID коллекции + дочерний элемент» —
            // начиная с двадцать третьего.  Поэтому видимость сдвинута на
            // поле относительно версий 3–4.
            const int childCount = integerChild(node, 22);
            if (childCount >= 0 && childCount <= 200) {
                const int visible = integerChild(node, 23 + 2 * childCount);
                if (visible == 0 || visible == 1) {
                    item.visible = visible != 0;
                }
            }
        }
        const int toolTipChildCount = integerChild(node, 21);
        if (formVersion != 2 && toolTipChildCount >= 0 && toolTipChildCount <= 200) {
            const std::size_t tailShift = 2 * static_cast<std::size_t>(toolTipChildCount);
            const int toolTip = integerChild(node, 23 + tailShift);
            if (toolTip >= 1 && toolTip <= 8) {
                item.toolTipRepresentation = toolTip;
            }
            // Видимость группы стоит перед представлением подсказки, на
            // `22 + 2·count`: положение зависит от числа детей, потому что
            // каждая пара — GUID коллекции и запись ребёнка.  Правило читалось
            // только у видов 3–6 и с оговоркой «у подменю и командной панели
            // запись устроена иначе» — замер показал, что формула у них та же.
            // 1228 форм `Documents` УТ 11.5.22: у 343 групп со
            // `<Visible>false</Visible>` поле 0, у видимых 1 — у подменю,
            // группы кнопок, обычной группы, страниц, страницы, группы
            // колонок, командной панели и контекстного меню (ADR-0226).
            const int visible = integerChild(node, 22 + tailShift);
            if (visible == 0 || visible == 1) {
                item.visible = visible != 0;
            }
        }
        // Группа колонок (вид 2): её блок расположения начинается с кода 2, а
        // не с 18/23/28/29, поэтому `findLayoutNode` его не находит, и
        // показ заголовка читается здесь — третьим полем блока.  Замер 27
        // групп колонок УТ 11.5.22: 12 со `<ShowTitle>false</ShowTitle>` дали 0,
        // 15 без тега — 1 (ADR-0226).
        if (item.groupKind == 2) {
            if (const TextNode* layout = node.child(20);
                layout != nullptr && layout->isList() && layout->children.size() > 2) {
                const int showTitle = layoutInteger(*layout, 2);
                if (showTitle == 0 || showTitle == 1) {
                    item.showTitle = showTitle != 0;
                }
            }
        }
        readGroupGeometry(node, nameIndex, &item);
    }

    // Автозаполнение командной панели (`<Autofill>false</Autofill>` в выгрузке):
    // у панели двадцатое поле записи — блок `{0,0,1}`, третье поле которого и
    // есть признак.  Замер по трём панелям формы документа «АвансовыйОтчет»:
    // у «Прочих расходов» 0 (в выгрузке `<Autofill>false</Autofill>`), у
    // «Документов закупки» и панели самой формы 1 (тега в выгрузке нет).
    // Признак важен для дополнений таблицы: их платформа выводит в панели,
    // только когда панель автозаполняется (ADR-0211).
    if (isGroupCode(item.typeCode, formVersion) && item.groupKind == 9) {
        const TextNode* autofill = node.child(20);
        if (autofill != nullptr && autofill->isList() && autofill->children.size() >= 3 &&
            integerChild(*autofill, 0) == 0 && integerChild(*autofill, 1) == 0) {
            const int flag = layoutInteger(*autofill, 2);
            if (flag == 0 || flag == 1) {
                item.hasAutofill = true;
                item.autofill = flag != 0;
            }
        }
    }

    // Ориентация страницы: у тега Page нет узла макета {29,…} обычной группы,
    // вместо него в записи лежит блок {18,…} из двадцати полей (замер
    // ADR-0189).  Ориентация (`Group`) записана тремя полями — 2, 16 и 17:
    // вертикальная — `0,0,0`, горизонтальная — `1,1,1`, всегда
    // горизонтальная — `1,1,3`, «если помещается» — `1,2,2`.  Показ заголовка
    // страницы (ShowTitle) — шестое поле блока, фон — девятое.
    if (isGroupCode(item.typeCode, formVersion) && item.groupKind == 4) {
        // Старая запись страницы (версия 2) держит её блок расположения в
        // двадцать первом поле, с кодом 11.  Ориентация лежит тем же
        // третьим полем блока, что и `Group` у современной страницы.
        if (formVersion == 2) {
            if (const TextNode* block = node.child(21);
                block != nullptr && block->isList() && integerChild(*block, 0) == 11) {
                const int orientation = layoutInteger(*block, 2);
                if (orientation == 0 || orientation == 1) {
                    item.orientation = orientation;
                }
            }
        }
        if (const TextNode* block = findBlockByCode(node, 18)) {
            if (const TextNode* mode = block->child(17)) {
                if (mode->isInteger()) {
                    item.pageMode = toInt(mode->toInteger());
                }
            }
            if (const TextNode* showTitle = block->child(6)) {
                if (showTitle->isInteger()) {
                    item.showTitle = showTitle->toInteger() != 0;
                }
            }
            item.backColor = colorAt(*block, 9);
            // `<TitleDataPath>` страницы — четвёртое поле блока `{18,…}`:
            // `{1,{29}}` у страницы «Закупки» авансового отчёта (ADR-0233).
            readTitleDataPath(*block, 4, &item);
            // Первое поле пары — 0 у вертикальной страницы и 1 у
            // горизонтальной; оно точнее, потому что не зависит от
            // уточняющего вида ориентации.
            const int horizontal = layoutInteger(*block, 2);
            if (horizontal == 0 || horizontal == 1) {
                item.orientation = horizontal;
            } else if (item.pageMode >= 0) {
                item.orientation = item.pageMode == 0 ? 0 : 1;
            }
        }
    }

    // Группа кнопок: блок `{2, {0}, 2, отображение}` поля 20, отображение —
    // четвёртое поле блока: 0 — авто, 2 — компактно (замер ADR-0189).
    if (isGroupCode(item.typeCode, formVersion) && item.groupKind == 6) {
        if (const TextNode* block = findBlockByCode(node, 2)) {
            const int representation = layoutInteger(*block, 3);
            if (representation >= 0) {
                item.buttonGroupRepresentation = representation;
            }
            // Источник команд — первое поле того же блока: `{0}` — свойство не
            // задано, `{0, <GUID коллекции элементов>}` — команды формы,
            // `{0, <GUID глобальных команд>}` — глобальные команды командной
            // панели, `{<номер>, <GUID коллекции элементов>}` — команды
            // элемента с этим номером (замер ADR-0190).  Имя элемента по
            // номеру подставляет resolveCommandSourceItems().
            if (const TextNode* source = block->child(1);
                source != nullptr && source->isList()) {
                const TextNode* guid = source->child(1);
                if (guid != nullptr && guid->isGuid()) {
                    const int itemId = layoutInteger(*source, 0);
                    const std::u16string collection = guid->normalizedGuid();
                    if (v8::base::equalsIgnoreCase(collection, kGlobalCommandsCollectionGuid)) {
                        item.commandSource = u"FormCommandPanelGlobalCommands";
                    } else if (v8::base::equalsIgnoreCase(collection,
                                                        kFormItemsCollectionGuid) &&
                               itemId >= 0) {
                        if (itemId == 0) {
                            item.commandSource = u"Form";
                        } else {
                            item.commandSource = u"Item";
                            item.commandSourceItemId = itemId;
                        }
                    }
                }
            }
        }
    }

    // Показ страниц: у тега Pages свой блок {4,…}, второе поле которого
    // 1 — закладки сверху (TabsOnTop), 0 — без закладок (None), 2 — закладки
    // снизу (TabsOnBottom).  В XML это `<PagesRepresentation>`; двоичная форма
    // пишет то же число, и от него зависит, рисует превью ленту закладок или
    // показывает страницу как есть.
    if (isGroupCode(item.typeCode, formVersion) && item.groupKind == 3) {
        if (const TextNode* block = findBlockByCode(node, 4)) {
            const int representation = layoutInteger(*block, 1);
            if (representation >= 0 && representation <= 2) {
                item.pagesRepresentation = representation;
                item.pagesAsTabs = representation != 0;
            }
        }
    }

    // Таблица тоже ссылается на данные: `{1,{16}}` — реквизит-таблица
    // значений, `{2,{1},{0,guid}}` — табличная часть объекта.  У таблицы имя
    // стоит на поле раньше, чем у поля, поэтому и путь сдвинут на поле позже.
    if (isTableCode(item.typeCode, formVersion) && nameIndex != kNoIndex) {
        if (formVersion == 2) {
            // У старой таблицы видимость стоит в её завершающем блоке
            // свойств (третье поле от конца блока), за списком колонок и
            // служебных детей.  Смещение от конца не зависит от числа
            // колонок: у таблиц 86…112 полей он всегда один и тот же.
            if (node.children.size() >= 19) {
                const int visible =
                    integerChild(node, node.children.size() - 19);
                if (visible == 0 || visible == 1) {
                    item.visible = visible != 0;
                }
            }
        }
        // Положение заголовка таблицы — поле сразу после имени (шестое):
        // у «Остатков бонусных баллов» с `<TitleLocation>Top</TitleLocation>`
        // там 3.  Значение по умолчанию у таблицы не `Auto`, как у поля, а
        // `None`: тег не пишется, когда значение равно умолчанию, и из 910
        // таблиц справочников УТ 11.5.22 явное `None` не встречается ни разу,
        // а `Auto` (7) и `Top` (27) записаны (замер ADR-0227).
        item.titleLocation = TitleLocation::None;
        if (const TextNode* location = node.child(nameIndex + 1)) {
            if (location->isInteger()) {
                const int value = toInt(location->toInteger());
                if (value >= 0 && value <= 5) {
                    item.titleLocation = static_cast<TitleLocation>(value);
                }
            }
        }
        if (const TextNode* path = node.child(nameIndex + 6)) {
            // У таблицы путь читается так же, как у поля: ссылка на
            // табличную часть объекта (`{2,{1},{0,guid}}`) нужна, чтобы
            // колонки получили синонимы из описания объекта (ADR-0134).
            item.dataPath = binaryDataPath(*path);
            if (item.dataPath.empty()) {
                parsePathIds(*path, &item);
            }
        }
        readTableGeometry(node, nameIndex, &item);
    }
    // Декорация: размеры и цвет текста — те же «хвостовые» смещения после
    // имени, что у полей, но со своими номерами.
    if (isDecorationCode(item.typeCode) && nameIndex != kNoIndex) {
        readDecorationGeometry(node, nameIndex, &item);
        item.textColor = colorAt(node, nameIndex + 8);
        // Вид декорации — то же поле, что код группы у группы (перед именем):
        // 1 — картинка (`PictureDecoration`), 0 — надпись.  У картинки
        // платформа не выводит подпись никогда.
        if (nameIndex > 2) {
            item.pictureDecoration = integerChild(node, nameIndex - 1) == 1;
        }
        // Гиперссылка декорации (`<Hyperlink>true</Hyperlink>`) — второй
        // элемент записи `{5,…}` в двенадцатом поле после имени: у ссылки
        // «Состояние ЭДО» и «Отгрузка клиенту запрещена» там 1, у обычных
        // надписей («Надпись расхождения», «Отступ реквизиты банка») — 0.
        // Прежний разбор брал пятое поле — это высота: надпись с
        // `<Height>1</Height>` без ссылки («Отступ реквизиты банка» формы
        // «БанковскиеСчетаОрганизаций») рисовалась синей ссылкой (ADR-0233).
        if (const TextNode* link = node.child(nameIndex + 12);
            link != nullptr && link->isList()) {
            item.hyperlink = integerChild(*link, 1) == 1;
        }
        // Пределы ширины надписи и картинки — через двадцать одно поле после
        // имени.  Без них надпись «Отсканируйте QR-код на печатной форме
        // документа» с `<AutoMaxWidth>false</AutoMaxWidth><MaxWidth>53</MaxWidth>`
        // выходила за границы, а картинка рядом — нет.
        readWidthLimits(node, nameIndex + 21, &item);
    }

    // Класс элемента: один и тот же тег Form.xml платформа писала разными
    // кодами в зависимости от сборки, выпустившей форму.  Код 2 у
    // автоматической командной панели от сборки не зависит.  Колонки таблицы —
    // это те же узлы-поля внутри элемента-таблицы, поэтому отдельный вид
    // Column разбор не выдаёт: вид колонки определяется родителем.
    if (isGroupCode(item.typeCode, formVersion)) {
        // Собственная командная панель формы записана группой со ссылкой
        // `{-1, GUID}`: в XML-выгрузке это `<AutoCommandBar name=
        // "ФормаКоманднаяПанель" id="-1">`, и платформа рисует её команды
        // строкой листа без рамки самой панели.  Остальные группы — Group
        // (замер формы документа «АвансовыйОтчет», ADR-0209).
        item.type = referenceId(node.child(1)) == -1 ? ItemType::AutoCommandBar
                                                    : ItemType::Group;
    } else if (isFieldCode(item.typeCode)) {
        item.type = ItemType::Field;
    } else if (isButtonCode(item.typeCode, formVersion)) {
        item.type = ItemType::Button;
    } else if (isTableCode(item.typeCode, formVersion)) {
        item.type = ItemType::Table;
    } else if (isDecorationCode(item.typeCode)) {
        item.type = ItemType::Decoration;
    } else if (isAdditionCode(item.typeCode)) {
        item.type = ItemType::Search;
    } else if (item.typeCode == 2) {
        item.type = ItemType::AutoCommandBar;
    } else {
        item.type = ItemType::Other;
    }

    // Положение элемента в родителе (GroupHorizontalAlign/GroupVerticalAlign)
    // читается с конца записи, поэтому делается после всех свойств.
    readElementAlignment(node, nameIndex, &item, formVersion);

    // Картинка элемента — пиктограмма команды или значок поля: запись стоит на
    // своём месте у каждого вида (у подменю — в узле вместе с представлением),
    // поэтому ищется по форме записи, а не по номеру поля.
    readPicture(node, &item);
    // У колонки таблицы первая запись картинки — шапка, а не картинка элемента:
    // `readPicture` нашла её по форме записи, поэтому роли раздаются по местам
    // (29 — шапка, 30 — картинка колонки, ADR-0215).
    if (column) {
        item.headerPicture = pictureField(node, 29);
        item.picture = pictureField(node, 30);
    }

    // Обработчики событий: наборы `{n,(GUID,"процедура")×n,1,0,…}` лежат и в
    // узле элемента, и в узле расположения (у поля ввода — `OnChange` в узле,
    // выбор и очистка — в расположении), поэтому собираются по форме записи
    // (замер ADR-0191).
    v8::metadata::readFormEvents(node, &item.events);

    for (const TextNode& child : node.children) {
        if (isItemNode(child)) {
            // Дети таблицы — её колонки: у них две записи картинки (шапка и
            // картинка колонки), см. `column` выше (ADR-0215).
            item.children.push_back(
                parseItem(child, isTableCode(item.typeCode, formVersion), formVersion));
        }
    }

    // Дополнения элемента — те же три узла со своим кодом вида перед именем:
    // 0 — строка поиска, 1 — состояние просмотра, 2 — управление поиском
    // (замер по форме документа «АвансовыйОтчет» 8.3.27: у таблицы «Прочие
    // расходы» детьми стоят `…СтрокаПоиска`, `…СостояниеПросмотра` и
    // `…УправлениеПоиском`, а в выгрузке это `<SearchStringAddition>`,
    // `<ViewStatusAddition>` и `<SearchControlAddition>`).  Платформа выводит
    // их в панели, а не в дереве элементов, поэтому в модели это признаки — как
    // в разборе XML (ADR-0211).  Панель несёт дополнения и сама: у «Прочих
    // расходов» строка поиска записана ребёнком командной панели.
    if (isTableCode(item.typeCode, formVersion) || item.type == ItemType::AutoCommandBar ||
        (isGroupCode(item.typeCode, formVersion) && item.groupKind == 9)) {
        for (const Item& child : item.children) {
            if (child.type != ItemType::Search) {
                continue;
            }
            if (child.groupKind == 0) {
                item.hasSearchString = true;
            } else if (child.groupKind == 2) {
                item.hasSearchControl = true;
            }
        }
    }
    return item;
}

// Дочерние элементы командной панели, группы кнопок и подменю — кнопки.
// Современная платформа пишет их тем же кодом поля (например, 34), но без
// вида поля; по коду они неотличимы от полей, а по месту — однозначно кнопки:
// 1С рисует их кнопками командной панели (сверено на «Номенклатуре» 8.3.27).
void markCommandBarButtons(std::vector<Item>* items, int parentGroupKind) {
    for (Item& item : *items) {
        if ((parentGroupKind == 9 || parentGroupKind == 6 || parentGroupKind == 1) &&
            item.type == ItemType::Field && item.fieldKindCode <= 0) {
            item.type = ItemType::Button;
        }
        const int groupKind = (item.type == ItemType::Group ||
                               item.type == ItemType::AutoCommandBar)
                                  ? item.groupKind
                                  : -1;
        markCommandBarButtons(&item.children, groupKind);
    }
}

/// Виды групп двоичной записи, которых нет в модели выгрузки: командная
/// панель записана группой вида 0, подменю — группой вида 1.  Выгрузка пишет
/// командную панель группой вида 9 (`<CommandBar>`), подменю — кнопкой
/// `<Popup>` с выпадающим списком, автокомандную панель — `AutoCommandBar`
/// (в записи это группа вида 9).  Приведение делается после разметки кнопок
/// панелей: она ищет их по виду группы, а у кнопки вида группы нет.  Замер
/// 40 форм `Documents` УТ 11.5.22: 124 подменю, 46 автопанелей, 10 командных
/// панелей, других групп с видами 0, 1 и 9 нет (ADR-0220).
void alignGroupKinds(std::vector<Item>* items) {
    for (Item& item : *items) {
        if (item.type == ItemType::Group) {
            if (item.groupKind == 0) {
                item.groupKind = 9;
            } else if (item.groupKind == 9) {
                item.type = ItemType::AutoCommandBar;
            } else if (item.groupKind == 1) {
                item.type = ItemType::Button;
                item.popup = true;
                item.groupKind = -1;
            }
        }
        alignGroupKinds(&item.children);
    }
}

// Источник команд ссылается на элемент номером, а XML-выгрузка — именем
// (`Item.Список`).  После разбора записи номера заменяются именами: так модель
// совпадает у двоичной формы и у `Form.xml` (замер ADR-0190).
void collectItemNames(const std::vector<Item>& items,
                      std::vector<std::pair<int, std::u16string>>* names) {
    for (const Item& item : items) {
        if (item.binaryId >= 0 && !item.name.empty()) {
            names->emplace_back(item.binaryId, item.name);
        }
        collectItemNames(item.children, names);
    }
}

void resolveCommandSourceItems(std::vector<Item>* items,
                               const std::vector<std::pair<int, std::u16string>>& names) {
    for (Item& item : *items) {
        if (item.commandSourceItemId >= 0 && item.commandSource == u"Item") {
            for (const auto& [id, name] : names) {
                if (id == item.commandSourceItemId) {
                    item.commandSource = u"Item." + name;
                    break;
                }
            }
        }
        resolveCommandSourceItems(&item.children, names);
    }
}

const Attribute* findFormAttribute(const Form& form, int id) {
    if (id < 0) {
        return nullptr;
    }
    for (const Attribute& attribute : form.attributes) {
        if (attribute.id == id) {
            return &attribute;
        }
    }
    return nullptr;
}

const Attribute* findFormAttributeByName(const Form& form, std::u16string_view name) {
    if (name.empty()) {
        return nullptr;
    }
    for (const Attribute& attribute : form.attributes) {
        if (v8::base::equalsIgnoreCase(attribute.name, name)) {
            return &attribute;
        }
    }
    return nullptr;
}

const Attribute* findFormColumn(const Attribute& table, int id) {
    if (id < 0) {
        return nullptr;
    }
    for (const Attribute& column : table.columns) {
        if (column.id == id) {
            return &column;
        }
    }
    return nullptr;
}

/// Колонка по имени элемента: двоичная форма склеивает имя колонки из имени
/// таблицы и имени реквизита-колонки («ТаблицаИтоговПоВалютам» + «Валюта»).
const Attribute* findFormColumnByName(const Attribute& table, std::u16string_view tableName,
                                      std::u16string_view itemName) {
    for (const Attribute& column : table.columns) {
        if (v8::base::equalsIgnoreCase(column.name, itemName)) {
            return &column;
        }
    }
    const std::u16string foldedTable = v8::base::foldCase(tableName);
    const std::u16string foldedItem = v8::base::foldCase(itemName);
    if (foldedTable.empty() || foldedItem.size() <= foldedTable.size() ||
        foldedItem.compare(0, foldedTable.size(), foldedTable) != 0) {
        return nullptr;
    }
    const std::u16string_view rest = std::u16string_view(itemName).substr(tableName.size());
    for (const Attribute& column : table.columns) {
        if (v8::base::equalsIgnoreCase(column.name, rest)) {
            return &column;
        }
    }
    return nullptr;
}

void applyFormAttribute(const Attribute& attribute, Item* item, bool withSynonym = true) {
    if (withSynonym && item->synonym.empty() && !attribute.synonym.empty()) {
        item->synonym = attribute.synonym;
    }
    if (item->valueKind == ValueKind::Unknown) {
        item->valueKind = attribute.kind;
    }
    // Многострочность в элемент не переносится: разбор выгрузки её тоже не
    // ставит (`applyAttributeSynonym`), а отрисовка спрашивает реквизит сама
    // (`fieldUsesTextEdit`).  Иначе поле «Вариант заполнения» из базы получало
    // `multiLine=1` при выключенном `<TextEdit>` и расходилось с выгрузкой
    // (ADR-0230).
}

/// Колонки таблицы значения: подписи, вид значения и путь данных.  Обход идёт
/// по всему поддереву таблицы, а не по прямым детям: колонки лежат и в
/// «Группа колонок» (`ColumnGroup`), и поле внутри группы оставалось без
/// реквизита — подписью ему становился синоним самой таблицы («Таблица
/// документов закупки» у колонки «Сумма», ADR-0217).  Путь данных колонки —
/// `<реквизит>.<имя колонки>`, как в XML-выгрузке; у динамического списка его
/// не ставят: там колонка без пути в шапку не попадает (ADR-0203).
void applyFormTableColumns(Item& table, const Attribute& attribute, bool dynamicList) {
    const std::function<void(std::vector<Item>*)> walk = [&](std::vector<Item>* items) {
        for (Item& child : *items) {
            if (child.type == ItemType::Field || child.type == ItemType::Column) {
                const Attribute* column = findFormColumn(attribute, child.columnId);
                // У динамического списка поле ищется только по номеру: имя
                // элемента совпадает с именем другой колонки списка
                // («СпособОтраженияРасхожденийПредставление» при поле
                // «СпособОтраженияРасхождений»), и поиск по имени подставил бы
                // подпись чужого поля (ADR-0220).
                if (column == nullptr && !dynamicList) {
                    column = findFormColumnByName(attribute, table.name, child.name);
                }
                if (column != nullptr) {
                    if (!dynamicList && child.dataPath.empty() && !column->name.empty()) {
                        child.dataPath = attribute.name + u"." + column->name;
                    }
                    applyFormAttribute(*column, &child);
                }
            }
            walk(&child.children);
        }
    };
    walk(&table.children);
}

/// Подписи из реквизитов формы.  Двоичная форма не пишет заголовок поля,
/// который 1С выводит по синониму реквизита формы, а колонки таблицы значений
/// адресует номерами, а не именами: без этого шага поля панели назывались бы
/// «Поле», а колонки — «ТаблицаИтоговПоВалютамВалюта».  Номера пути
/// подставляются так же, как applyObjectInfo подставляет UUID реквизитов
/// объекта (ADR-0127).  Путь данных ставится и элементу, и таблице: модель
/// двоичной формы без него расходилась с выгрузкой у всех элементов,
/// привязанных к реквизитам формы (ADR-0216), а раскладка ищет реквизит по
/// пути (ADR-0217).
void applyFormAttributesToItems(const Form& form, std::vector<Item>* items, bool insideTable) {
    for (Item& item : *items) {
        if (item.type == ItemType::Table) {
            const Attribute* table = findFormAttribute(form, item.attributeId);
            if (table == nullptr || table->columns.empty()) {
                const Attribute* byName = findFormAttributeByName(form, item.name);
                if (byName != nullptr) {
                    table = byName;
                }
            }
            if (table != nullptr) {
                // Таблица, привязанная к полю реквизита формы, а не к самому
                // реквизиту: «КомпоновщикНастроекПользовательскиеНастройки» —
                // это `КомпоновщикНастроек.UserSettings`, и номер поля стоит
                // вторым отрезком пути (`{2,{1},{1}}`).  У таблицы самого
                // реквизита второго отрезка нет, поэтому имя поля берётся
                // только когда номер разобран (ADR-0227).
                const Attribute* column = item.columnId >= 0
                                              ? findFormColumn(*table, item.columnId)
                                              : nullptr;
                if (item.dataPath.empty()) {
                    item.dataPath = column == nullptr || column->name.empty()
                                        ? table->name
                                        : table->name + u"." + column->name;
                }
                applyFormTableColumns(item, *table, isDynamicListTable(form, item));
            }
            applyFormAttributesToItems(form, &item.children, true);
            continue;
        }
        if (!insideTable) {
            if (const Attribute* attribute = findFormAttribute(form, item.attributeId)) {
                // Поле колонки реквизита-таблицы (например, часть стандартного
                // периода) адресовано номером колонки: путь у выгрузки —
                // `<реквизит>.<колонка>`, а не имя реквизита.  Подписи у
                // такого поля выгрузка тоже не даёт — подпись стоит в самом
                // элементе, поэтому синоним реквизита не переносится
                // (ADR-0220).
                const Attribute* column = findFormColumn(*attribute, item.columnId);
                if (column == nullptr || column->name.empty()) {
                    column = nullptr;
                }
                if (item.dataPath.empty()) {
                    item.dataPath = column == nullptr
                                        ? attribute->name
                                        : attribute->name + u"." + column->name;
                }
                applyFormAttribute(*attribute, &item, column == nullptr);
            }
        }
        applyFormAttributesToItems(form, &item.children, insideTable);
    }
}

// ---------------------------------- путь динамического списка ----

/// Колонки динамического списка двоичная запись адресует номером
/// (`{2,{1},{16}}` — реквизит 1, колонка 16), а не путём, как XML-выгрузка
/// (`Список.СуммаОтклонено`).  Без пути раскладка не могла ни подписать
/// колонку синонимом реквизита объекта, ни отбросить элемент без пути —
/// «Перерасход» формы списка авансовых отчётов (ADR-0203, ADR-0206).
/// Таблица получает путь реквизита, а её колонки — `<реквизит>.<имя элемента>`.
void linkDynamicListColumns(const Form& form, std::vector<Item>* items) {
    for (Item& item : *items) {
        if (item.type == ItemType::Table) {
            const Attribute* list = nullptr;
            for (const Attribute& attribute : form.attributes) {
                if (attribute.typeHint != u"cfg:DynamicList") {
                    continue;
                }
                const bool matches =
                    !item.dataPath.empty()
                        ? v8::base::equalsIgnoreCase(attribute.name, item.dataPath)
                        : attribute.id >= 0 && attribute.id == item.attributeId;
                if (matches) {
                    list = &attribute;
                    break;
                }
            }
            if (list != nullptr) {
                if (item.dataPath.empty()) {
                    item.dataPath = list->name;
                }
                // Имя элемента таблицы склеено из имени реквизита и имени поля
                // («СписокВыполненныхРабот» + «Организация»), а путь данных у
                // выгрузки — `<реквизит>.<поле>`.  Без снятия приставки колонка
                // получала путь `СписокВыполненныхРабот.СписокВыполненныхРаботОрганизация`
                // и оставалась без синонима реквизита объекта (ADR-0218).
                const std::u16string foldedList = v8::base::foldCase(list->name);
                const auto fieldOf = [&](const Item& node) -> std::u16string {
                    if (foldedList.empty()) {
                        return node.name;
                    }
                    const std::u16string folded = v8::base::foldCase(node.name);
                    if (folded.size() > foldedList.size() &&
                        folded.compare(0, foldedList.size(), foldedList) == 0) {
                        return node.name.substr(foldedList.size());
                    }
                    return node.name;
                };
                std::function<void(std::vector<Item>*)> fill = [&](std::vector<Item>* nodes) {
                    for (Item& node : *nodes) {
                        // Номер колонки есть только у пути вида `{2,{n},{m}}`:
                        // элемент без пути («Перерасход») остаётся без DataPath,
                        // и в шапку списка он не попадает — как у платформы.
                        // Имя поля берётся из таблицы полей списка (номера
                        // полей читает `readDynamicListFields`): имя элемента —
                        // имя отображения и с полем списка не совпадает
                        // («ИтогоИзрасходовано» при поле
                        // «СуммаИзрасходовано», ADR-0220).
                        if ((node.type == ItemType::Field || node.type == ItemType::Column) &&
                            node.dataPath.empty() && !node.name.empty() && node.columnId >= 0) {
                            const Attribute* column = findFormColumn(*list, node.columnId);
                            node.dataPath = list->name + u"." +
                                            (column != nullptr && !column->name.empty()
                                                 ? column->name
                                                 : fieldOf(node));
                        }
                        fill(&node.children);
                    }
                };
                fill(&item.children);
            }
        }
        linkDynamicListColumns(form, &item.children);
    }
}

// ------------------------------------- пути данных по ссылкам формы ----
/// Десятичное число из отрезка пути: `#12` даёт 12, всё прочее — -1.
int parseDecimal(std::u16string_view text) {
    if (text.empty()) {
        return -1;
    }
    int value = 0;
    for (const char16_t ch : text) {
        if (ch < u'0' || ch > u'9') {
            return -1;
        }
        value = value * 10 + static_cast<int>(ch - u'0');
        if (value > 1000000000) {
            return -1;
        }
    }
    return value;
}

/// Дополнительные колонки таблиц формы — вычисляемые колонки, объявленные в
/// самой форме (`<AdditionalColumns table="Объект.Услуги">`), а не в
/// метаданных.  В разделе реквизитов они лежат группами
/// `{0,{2,{1},{0,guid ТЧ}},<число>,{5,<номер>,0,"<имя>",…}×N}`, а поле
/// ссылается на такую колонку парой `{номер, GUID коллекции}`.  Имя
/// собирается здесь: таблица ключей — GUID табличной части, затем номер
/// колонки (ADR-0219).
void collectAdditionalColumns(
    const TextNode& node,
    std::map<std::u16string, std::map<int, std::u16string>>* out) {
    if (!node.isList()) {
        return;
    }
    const TextNode* table = node.child(1);
    const int count = integerChild(node, 2);
    if (integerChild(node, 0) == 0 && count > 0 && count <= 1024 &&
        table != nullptr && table->isList() && table->children.size() == 3 &&
        node.children.size() >= 3 + static_cast<std::size_t>(count)) {
        std::u16string section;
        const TextNode* kind = table->child(0);
        const TextNode* segment = table->child(2);
        if (kind != nullptr && kind->isInteger() && toInt(kind->toInteger()) == 2 &&
            segment != nullptr && segment->isList() && segment->children.size() == 2 &&
            segment->child(1) != nullptr && segment->child(1)->isGuid()) {
            section = segment->child(1)->scalar();
        }
        if (!section.empty()) {
            std::map<int, std::u16string>& columns = (*out)[section];
            for (int index = 0; index < count; ++index) {
                const TextNode* column = node.child(3 + static_cast<std::size_t>(index));
                if (column == nullptr || !column->isList() ||
                    column->children.size() < 4) {
                    continue;
                }
                const int id = integerChild(*column, 1);
                const TextNode* name = column->child(3);
                if (id < 0 || name == nullptr || !name->isScalar()) {
                    continue;
                }
                columns[id] = name->scalar();
            }
        }
    }
    for (const TextNode& child : node.children) {
        collectAdditionalColumns(child, out);
    }
}

/// Номера элементов формы: на них ссылаются пути, привязанные к текущей
/// строке таблицы (`Items.#<номер>.CurrentData.<поле>`).  Номера уникальны
/// только внутри коллекции: у служебных записей (контекстное меню, подсказка)
/// свои коллекции со своими номерами, поэтому в таблицу попадают только
/// таблицы — «текущие данные» есть лишь у них, и только у них имя непустое.
void collectItemIds(const std::vector<Item>& items,
                    std::unordered_map<int, const Item*>* out) {
    for (const Item& item : items) {
        if (item.binaryId >= 0 && item.type == ItemType::Table &&
            !item.name.empty()) {
            (*out)[item.binaryId] = &item;
        }
        collectItemIds(item.children, out);
    }
}

/// Имя стандартного реквизита объекта по отрицательному коду в пути к данным.
/// Код считает позицию реквизита в списке вида объекта, поэтому одно и то же
/// число у документа и справочника значит разное: `-5` у документа — ссылка
/// (`Ref`), у справочника — владелец (`Owner`), а ссылка справочника — `-8`.
/// Таблица снята замером 8.3.27 (карта формата, ADR-0166) и проверена на
/// путях `{2,{1},{-5}}`/`{2,{1},{-8}}` в 1228 формах `Documents` и 1198 формах
/// `Catalogs` УТ 11.5.22 (ADR-0226).
struct StandardObjectSegment {
    std::u16string_view code;
    std::u16string_view document;
    std::u16string_view catalog;
};

constexpr StandardObjectSegment kStandardObjectSegments[] = {
    {u"-2", u"Number", u"Code"},
    {u"-3", u"Date", u"Description"},
    {u"-4", u"DeletionMark", u"Parent"},
    {u"-5", u"Ref", u"Owner"},
    {u"-6", u"DataVersion", u""},
    {u"-7", u"Posted", u"DeletionMark"},
    {u"-8", u"RegisterRecords", u"Ref"},
    {u"-13", u"", u"PredefinedDataName"},
};

/// Раскрытие кодов стандартных реквизитов в пути `Объект.<код>`.  Вид
/// владельца знает вызывающий (`parseForm`), и без него отрезок остаётся
/// кодом: чужое имя («Объект.Ref» у справочника) хуже видимого кода.
void resolveStandardObjectSegments(const Form& form, std::vector<Item>* items) {
    const bool document = v8::base::equalsIgnoreCase(form.object.kind, u"Document") ||
                          v8::base::equalsIgnoreCase(form.object.kind, u"Документ");
    const bool catalog = v8::base::equalsIgnoreCase(form.object.kind, u"Catalog") ||
                         v8::base::equalsIgnoreCase(form.object.kind, u"Справочник");
    constexpr std::u16string_view root = u"Объект.";
    for (Item& item : *items) {
        if ((document || catalog) && item.dataPath.starts_with(root)) {
            const std::u16string_view rest =
                std::u16string_view(item.dataPath).substr(root.size());
            for (const StandardObjectSegment& entry : kStandardObjectSegments) {
                if (rest != entry.code) {
                    continue;
                }
                const std::u16string_view name =
                    document ? entry.document : entry.catalog;
                if (!name.empty()) {
                    item.dataPath = u"Объект." + std::u16string(name);
                }
                break;
            }
        }
        resolveStandardObjectSegments(form, &item.children);
    }
}

/// Подстановка имён по ссылкам самой формы: номер элемента в
/// `Items.#<номер>.CurrentData.<поле>` заменяется именем таблицы, номер
/// колонки реквизита-таблицы значений — её именем, а номер дополнительной
/// колонки в `Объект.<ТЧ>.#<номер>` — именем колонки.  Имена реквизитов
/// метаданных по GUID подставляет `applyObjectInfo` — разбор формы от
/// метаданных не зависит (ADR-0219).
void resolvePathMarkers(const Form& form, std::vector<Item>* items,
                        const std::unordered_map<int, const Item*>& itemsById,
                        const std::map<std::u16string, std::map<int, std::u16string>>&
                            additionalColumns) {
    constexpr std::u16string_view itemsMark = u"Items.#";
    constexpr std::u16string_view currentData = u"CurrentData.";
    for (Item& item : *items) {
        std::u16string& path = item.dataPath;
        if (path.starts_with(itemsMark)) {
            const std::size_t dot = path.find(u'.', itemsMark.size());
            const int itemId = dot == std::u16string::npos
                                   ? -1
                                   : parseDecimal(std::u16string_view(path).substr(
                                         itemsMark.size(), dot - itemsMark.size()));
            const std::u16string_view rest =
                dot == std::u16string::npos
                    ? std::u16string_view()
                    : std::u16string_view(path).substr(dot + 1);
            const auto found = itemsById.find(itemId);
            if (found == itemsById.end() || !rest.starts_with(currentData)) {
                path.clear();
            } else {
                const Item* table = found->second;
                const std::u16string_view field = rest.substr(currentData.size());
                if (!field.empty() && field[0] == u'#') {
                    std::u16string columnName;
                    const Attribute* attribute = nullptr;
                    for (const Attribute& candidate : form.attributes) {
                        const bool matches =
                            table->attributeId >= 0
                                ? candidate.id == table->attributeId
                                : v8::base::equalsIgnoreCase(candidate.name, table->name);
                        if (matches) {
                            attribute = &candidate;
                            break;
                        }
                    }
                    if (attribute != nullptr) {
                        const int columnId = parseDecimal(field.substr(1));
                        for (const Attribute& column : attribute->columns) {
                            if (column.id == columnId) {
                                columnName = column.name;
                                break;
                            }
                        }
                    }
                    if (columnName.empty()) {
                        path.clear();
                    } else {
                        path = u"Items." + table->name + u".CurrentData." + columnName;
                    }
                } else {
                    path = u"Items." + table->name + u".CurrentData." +
                           std::u16string(field);
                }
            }
        } else if (path.starts_with(u"Объект.")) {
            const std::size_t lastDot = path.rfind(u'.');
            const std::u16string_view segment =
                lastDot == std::u16string::npos
                    ? std::u16string_view()
                    : std::u16string_view(path).substr(lastDot + 1);
            if (segment.size() > 1 && segment[0] == u'#') {
                const auto section = additionalColumns.find(path.substr(7, lastDot - 7));
                if (section != additionalColumns.end()) {
                    const auto column =
                        section->second.find(parseDecimal(segment.substr(1)));
                    if (column != section->second.end()) {
                        path = path.substr(0, lastDot + 1) + column->second;
                    }
                }
            }
        }
        resolvePathMarkers(form, &item.children, itemsById, additionalColumns);
    }
}

/// Подстановка имени реквизита формы в корень пути: двоичная запись адресует
/// реквизит номером (`#attr3`), а раздел реквизитов прочитан позже, чем пути.
/// Номера реквизитов формы постоянны (`<Attribute … id="3">` выгрузки), и
/// выгрузка пишет в пути именно имя — `КомпоновщикНастроек.Settings.Filter`
/// (ADR-0229).  Номер без реквизита путь очищает: чужое имя хуже пустого.
/// Тем же номером адресован и путь заголовка группы (`<TitleDataPath>`):
/// `#attr59` → «ЗаголовокСтраницаБанк» (ADR-0233).
void resolveFormAttributeRoots(const Form& form, std::vector<Item>* items) {
    constexpr std::u16string_view mark = kFormAttributeRootMark;
    const auto resolve = [&form, mark](std::u16string* path) {
        if (!path->starts_with(mark)) {
            return;
        }
        const std::size_t dot = path->find(u'.');
        const std::u16string_view number =
            std::u16string_view(*path).substr(
                mark.size(), dot == std::u16string::npos ? std::string::npos
                                                         : dot - mark.size());
        const Attribute* attribute = findFormAttribute(form, parseDecimal(number));
        if (attribute == nullptr || attribute->name.empty()) {
            path->clear();
        } else if (dot == std::u16string::npos) {
            *path = attribute->name;
        } else {
            *path = attribute->name + path->substr(dot);
        }
    };
    for (Item& item : *items) {
        resolve(&item.dataPath);
        resolve(&item.titleDataPath);
        resolveFormAttributeRoots(form, &item.children);
    }
}

// ------------------------------------------------ команды кнопок ----
/// Имя стандартной команды платформы → вид, которым её адресует выгрузка
/// (`Form.StandardCommand.<вид>`).  Двоичная форма отдельного поля не пишет:
/// у команды формы вид выводится из её имени, у кнопки панели — из хвоста
/// имени элемента (`<Таблица>Найти`, `ФормаСправка`).  Замер по 40 формам
/// `Documents` УТ 11.5.22 (ADR-0217): без словаря кнопки панели подписывались
/// «Find»/«CancelSearch», а кнопки формы — «ФормаСправка», «СписокСоздать».
struct StandardCommandName {
    const char16_t* name;
    const char16_t* standard;
};

const StandardCommandName kStandardCommandNames[] = {
    {u"провестиизкрыть", u"PostAndClose"},
    {u"провестиизакрыть", u"PostAndClose"},
    {u"записатьизкрыть", u"WriteAndClose"},
    {u"записатьизакрыть", u"WriteAndClose"},
    {u"провестидокумент", u"Post"},
    {u"провести", u"Post"},
    {u"записатьдокумент", u"Write"},
    {u"записать", u"Write"},
    {u"добавить", u"Add"},
    {u"переместитьвверх", u"MoveUp"},
    {u"переместитьвниз", u"MoveDown"},
    {u"копировать", u"Copy"},
    {u"удалить", u"Delete"},
    {u"обновить", u"Refresh"},
    // Команды панели таблицы: у кнопки нет записи команды, ссылка ведёт в
    // коллекцию стандартных команд платформы.
    {u"найти", u"Find"},
    {u"отменитьпоиск", u"CancelSearch"},
    {u"расширенныйпоиск", u"AdvancedSearch"},
    {u"закончитьредактирование", u"EndEdit"},
    {u"сортироватьповозрастанию", u"SortAsc"},
    {u"сортироватьпоубыванию", u"SortDesc"},
    // Стандартные команды самой формы и списка: имя кнопки склеено из
    // префикса («Форма», «Список», имя таблицы) и вида команды.
    {u"справка", u"Help"},
    {u"изменитьформу", u"CustomizeForm"},
    {u"создать", u"Create"},
    // Кнопка «Закрыть» панели формы: в 40 формах `Documents` её нет (у документа
    // «Провести и закрыть»), а в формах элемента справочников есть, и без этой
    // записи подписью становилось имя элемента — «ФормаЗакрыть» вместо
    // «Закрыть» (замер форм `Catalogs`, ADR-0226).
    {u"закрыть", u"Close"},
    {u"выделитьвсе", u"SelectAll"},
    {u"установитьпометкуудаления", u"SetDeletionMark"},
    {u"историяизменений", u"ChangeHistory"},
    {u"отменапроведения", u"UndoPosting"},
    {u"перечитать", u"Reread"},
};

/// Вид стандартной команды платформы по имени команды формы.  Отдельного
/// поля у двоичной формы нет, а имена стандартных команд постоянны:
/// «ПровестиИЗакрыть», «ЗаписатьДокумент», «Добавить».  Пусто — команда
/// формы, а не платформы; у XML-выгрузки это же видно по пути
/// `Form.StandardCommand.<вид>`.
std::u16string standardCommandFromName(std::u16string_view name) {
    const std::u16string folded = v8::base::foldCase(name);
    for (const StandardCommandName& entry : kStandardCommandNames) {
        if (folded == entry.name) {
            return entry.standard;
        }
    }
    return std::u16string();
}

/// Вид стандартной команды платформы по GUID из ссылки кнопки.  Двоичная
/// кнопка со стандартной командой записана парой `{0,GUID}`: нулевой номер
/// вместо номера команды формы, а GUID у каждой стандартной команды свой —
/// `<CommandName>Form.StandardCommand.Close</CommandName>` выгрузки.  Имя
/// элемента при этом ни о чём не говорит: кнопки «Отмена» (обработка
/// «Бизнес-сеть», форма «Отправка приглашения») и «КомандаЗакрытьОдиночная»
/// (та же обработка, форма «Регистрация организаций») — это `Close`, и по
/// хвосту имени вид не находился.  Замер 34 форм `DataProcessors`,
/// `Documents`, `Catalogs` и `Reports` УТ 11.5.22: каждая пара GUID→вид
/// встретилась с одним и тем же видом и без противоречий (ADR-0229).
struct StandardCommandGuid {
    const char16_t* guid;
    const char16_t* standard;
};

const StandardCommandGuid kStandardCommandGuids[] = {
    {u"3772996b-41f4-4c47-a5a8-ea397db424ae", u"Close"},
    {u"679b62d9-ff72-4329-bf3a-c0c32b311dd2", u"Cancel"},
    {u"39bb0fe9-771d-4dd5-8a6e-2d16984523af", u"Help"},
    {u"198ea630-fda2-4cda-8a23-f999f4c67ee6", u"CustomizeForm"},
    {u"b0c9afb6-320c-4e36-be21-8f6d48116415", u"LoadReportSettings"},
    {u"7910bb04-ddcc-4e5d-89f0-104c6ad0f187", u"SaveReportSettings"},
    {u"239f0103-8de9-4fdf-b485-eb5531da7e51", u"SaveValues"},
    {u"71e0226e-ebb2-4e33-8745-0a94a01bbf15", u"RestoreValues"},
};

std::u16string standardCommandFromGuid(std::u16string_view guid) {
    if (guid.empty()) {
        return std::u16string();
    }
    for (const StandardCommandGuid& entry : kStandardCommandGuids) {
        if (v8::base::equalsIgnoreCase(guid, entry.guid)) {
            return entry.standard;
        }
    }
    return std::u16string();
}

/// Вид стандартной команды по хвосту имени элемента: имя кнопки склеено из
/// префикса и вида команды — «СписокРаспоряженийНайти» в панели формы,
/// «ФормаСправка», «СписокСоздать».  Берётся самый длинный известный вид,
/// которым имя заканчивается, иначе «удалить» съело бы «ОтменитьУдаление»
/// (ADR-0217).
/// Вид стандартной команды по хвосту имени элемента: имя кнопки склеено из
/// префикса (области видимости) и вида команды — «СписокРаспоряженийНайти» в
/// панели формы, «ФормаСправка», «СписокСоздать».  Берётся самый длинный
/// известный вид, которым имя заканчивается, иначе «удалить» съело бы
/// «ОтменитьУдаление» (ADR-0217).
std::u16string standardCommandFromSuffix(std::u16string_view name) {
    const std::u16string folded = v8::base::foldCase(name);
    // Имя элемента формы уникально, и платформа дописывает к нему номер, если
    // такое имя уже занято: в «Настройке отчетов для расшифровки» две кнопки
    // поиска — «ФормаНайти» и «ФормаНайти1», и вид у обеих `Find` (замер 40
    // форм `Catalogs`, ADR-0227).  Цифры отбрасываются только для поиска вида:
    // само имя элемента остаётся прежним.
    std::size_t end = folded.size();
    while (end > 0 && folded[end - 1] >= u'0' && folded[end - 1] <= u'9') {
        --end;
    }
    const StandardCommandName* best = nullptr;
    std::size_t bestLength = 0;
    for (const StandardCommandName& entry : kStandardCommandNames) {
        const std::size_t length = std::char_traits<char16_t>::length(entry.name);
        if (length == 0 || length > end || length <= bestLength) {
            continue;
        }
        if (folded.compare(end - length, length, entry.name) != 0) {
            continue;
        }
        best = &entry;
        bestLength = length;
    }
    return best == nullptr ? std::u16string() : std::u16string(best->standard);
}

/// Уточнения, которые платформа дописывает после вида команды в имени
/// элемента: «ФормаНайтиВсеДействия» — это `Find` в области «все действия»,
/// «ИзменитьФормуВсеФункции» — `CustomizeForm` в той же области.  Замер 40
/// форм `Reports` УТ 11.5.22 (ADR-0228).  Без списка имя «НайтиСледующий»
/// следовало бы считать `Find`, а это другая команда — её вида в словаре нет,
/// и подписью остаётся имя элемента.
bool isCommandQualifier(std::u16string_view folded) {
    return folded == u"вседействия" || folded == u"всефункции";
}

/// Представление кнопки, которое 1С выводит для стандартной команды, когда
/// записи представления нет: «Записать» и «Провести» стоят пиктограммами (так
/// их пишет и XML-выгрузка тегом <Representation>Picture</Representation>), а
/// «Провести и закрыть» — подписью.  У команды таблицы без записи в форме вид
/// не выводится вовсе: подпись берётся из имени, представление остаётся `Auto`,
/// и 1С рисует «Добавить» подписью 84 px (замер клиента 8.3.27, ADR-0210).
std::u16string standardCommandRepresentation(std::u16string_view standard) {
    if (standard == u"Write" || standard == u"Post") {
        return u"Picture";
    }
    return std::u16string();
}

/// Имя элемента без имени таблицы впереди: у кнопки панели таблицы имя
/// склеено из имени таблицы и имени команды («ТаблицаДокументовЗакупки» +
/// «Найти»).  Пусто — имя таблицей не начинается.
std::u16string stripTablePrefix(std::u16string_view table, std::u16string_view name) {
    if (table.empty() || name.size() <= table.size()) {
        return {};
    }
    const std::u16string foldedTable = v8::base::foldCase(table);
    const std::u16string foldedName = v8::base::foldCase(name);
    if (foldedTable.empty() || foldedName.size() <= foldedTable.size() ||
        foldedName.compare(0, foldedTable.size(), foldedTable) != 0) {
        return {};
    }
    return std::u16string(name.substr(table.size()));
}

/// Ссылки кнопок на команды формы: двоичная кнопка хранит номер команды и
/// своей подписи не имеет, поэтому до этого шага панель остаётся безымянной
/// (1С же подписывает кнопки синонимами команд).  Ссылка записана парой
/// `{номер, GUID коллекции}`: у команды формы GUID общий на всю коллекцию, у
/// стандартной команды платформы — свой.  Без сравнения GUID «Найти» с
/// номером 3 находила первую команду формы с тем же номером и подписывалась
/// «Исключить строки» (ADR-0217).  Стандартные команды таблиц записи в форме
/// не имеют — их подпись берётся из имени кнопки после имени таблицы.
void applyCommandReferences(Form* form) {
    for (Command& command : form->commands) {
        if (command.standardCommand.empty()) {
            command.standardCommand = standardCommandFromName(command.name);
        }
    }
    const auto findCommand = [form](int id, std::u16string_view guid) -> const Command* {
        if (id < 0) {
            return nullptr;
        }
        const Command* byNumber = nullptr;
        for (const Command& command : form->commands) {
            if (command.id != id) {
                continue;
            }
            // Пустой GUID — в записи его нет: тогда годится номер, как раньше.
            if (guid.empty() || command.collectionGuid.empty()) {
                if (byNumber == nullptr) {
                    byNumber = &command;
                }
                continue;
            }
            if (v8::base::equalsIgnoreCase(command.collectionGuid, guid)) {
                return &command;
            }
        }
        return byNumber;
    };
    const std::function<void(std::vector<Item>*, std::u16string_view)> walk =
        [&](std::vector<Item>* items, std::u16string_view table) {
            for (Item& item : *items) {
                const std::u16string_view tableForChildren =
                    item.type == ItemType::Table ? std::u16string_view(item.name) : table;
                if (item.type == ItemType::Button && item.commandId >= 0) {
                    if (const Command* command =
                            findCommand(item.commandId, item.commandRefGuid)) {
                        item.commandName = u"Form.Command." + command->name;
                        if (item.title.empty()) {
                            item.title = command->synonym.empty()
                                             ? humanTitleFromName(command->name)
                                             : command->synonym;
                        }
                        if (item.tooltip.empty() && !command->synonym.empty()) {
                            item.tooltip = command->synonym;
                        }
                        // Сочетание клавиш меню «Еще» берёт у команды: в записи
                        // кнопки его нет (ADR-0213).
                        if (item.shortcut.empty() && !command->shortcut.empty()) {
                            item.shortcut = command->shortcut;
                        }
                        // Представление у объявленной команды формы берётся
                        // только из записи кнопки (0 — подпись, 1 — пиктограмма,
                        // 2 — пиктограмма с подписью, 3 — тега в выгрузке нет).
                        // Выводить его из имени команды нельзя: выгрузка
                        // материализует `<Representation>` по фактическому
                        // значению и пишет `Picture` только там, где 1С рисует
                        // пиктограмму.  В корпусе УТ 11.5.22 у кнопок команды
                        // «Записать» тега нет в 80 случаях из 89, а у
                        // «ЗаписатьДокумент» `Picture` стоит в 193 из 223;
                        // прежний вывод из имени делал «Записать» формой
                        // «Параметры прописи валюты (_en)» пиктограммой 30 px
                        // вместо подписи 79 px (ADR-0234).
                        if (item.buttonRepresentation == u"Picture") {
                            item.commandBarButton = true;
                        }
                        // Картинка кнопки с `Representation=Picture` живёт в
                        // команде, а не в записи кнопки: «Считать карту
                        // лояльности» у клиента УТ — значок 30 px.
                        if (item.picture.empty() && !command->picture.empty() &&
                            item.buttonRepresentation != u"Text") {
                            item.picture = command->picture;
                            item.pictureTransparent = command->pictureTransparent;
                        }
                    } else {
                        // Стандартная команда платформы: записи в форме нет,
                        // ссылка ведёт в её собственную коллекцию.  Имя
                        // элемента склеено из префикса и вида команды:
                        // «ТаблицаНайти» — в панели таблицы, «СписокСправка»,
                        // «ФормаСправка» — в панели формы, поэтому префикс
                        // ищется и по имени таблицы, и по хвосту словаря.
                        // Представление остаётся `Auto` (пустым): у клиента
                        // 8.3.27 «Добавить» на панели табличной части —
                        // подпись 84 px, а не пиктограмма (ADR-0210).
                        const std::u16string suffix = stripTablePrefix(table, item.name);
                        std::u16string kind =
                            standardCommandFromGuid(item.commandRefGuid);
                        if (kind.empty()) {
                            kind = standardCommandFromName(suffix.empty() ? item.name : suffix);
                        }
                        if (kind.empty()) {
                            // «ФормаНайтиВсеДействия» и
                            // «ИзменитьФормуВсеФункции»: уточнение области
                            // видимости отбрасывается, вид ищется по остатку
                            // имени (ADR-0228).
                            const std::u16string_view full =
                                suffix.empty() ? std::u16string_view(item.name)
                                               : std::u16string_view(suffix);
                            const std::u16string folded = v8::base::foldCase(full);
                            for (std::size_t length = 1; length < folded.size(); ++length) {
                                if (!isCommandQualifier(folded.substr(length))) {
                                    continue;
                                }
                                kind = standardCommandFromSuffix(full.substr(0, length));
                                break;
                            }
                        }
                        if (kind.empty()) {
                            kind = standardCommandFromSuffix(item.name);
                        }
                        if (!kind.empty() && item.commandName.empty()) {
                            item.commandName =
                                table.empty()
                                    ? u"Form.StandardCommand." + kind
                                    : u"Form.Item." + std::u16string(table) +
                                          u".StandardCommand." + kind;
                        }
                        if (item.title.empty()) {
                            const std::u16string caption = standardCommandTitle(kind);
                            // Словарь подписей не знает вида — подписью
                            // становится имя элемента (humanTitleFromName):
                            // так же подписывает кнопку и разбор выгрузки,
                            // у которой вид команды стоит в пути, но подписи
                            // нет (ADR-0224).  Вид команды («SetDeletionMark»)
                            // подписью не становится: это ключ, а не текст.
                            item.title = caption.empty() ? humanTitleFromName(item.name)
                                                         : caption;
                        }
                        if (item.buttonRepresentation.empty()) {
                            item.buttonRepresentation = standardCommandRepresentation(kind);
                        }
                    }
                }
                walk(&item.children, tableForChildren);
            }
        };
    walk(&form->items, std::u16string_view());
}

} // namespace

std::u16string normalizeFormText(const std::u16string& text) {
    return normalizedText(text);
}

std::u16string humanTitleFromName(std::u16string_view name) {
    std::u16string result;
    result.reserve(name.size() + 8);
    for (const char16_t ch : name) {
        if (ch >= u'A' && ch <= u'Z' && !result.empty()) {
            result += u' ';
        }
        result += ch;
    }
    return result;
}

std::u16string standardCommandFromPath(std::u16string_view commandName) {
    constexpr std::u16string_view kMarker = u"StandardCommand.";
    const std::size_t marker = commandName.rfind(kMarker);
    if (marker == std::u16string_view::npos) {
        return std::u16string();
    }
    const std::u16string_view rest = commandName.substr(marker + kMarker.size());
    const std::size_t dot = rest.find_first_of(u'.');
    const std::u16string_view tail = rest.substr(0, dot);
    return std::u16string(tail);
}

std::u16string standardCommandTitle(std::u16string_view standard) {
    if (standard == u"WriteAndClose") {
        return u"Записать и закрыть";
    }
    if (standard == u"Write") {
        return u"Записать";
    }
    if (standard == u"Undo") {
        return u"Отменить";
    }
    if (standard == u"Redo") {
        return u"Повторить";
    }
    if (standard == u"Create") {
        return u"Создать";
    }
    if (standard == u"Add") {
        return u"Добавить";
    }
    if (standard == u"Copy") {
        return u"Скопировать";
    }
    if (standard == u"Delete") {
        return u"Удалить";
    }
    if (standard == u"MoveUp") {
        return u"Переместить вверх";
    }
    if (standard == u"MoveDown") {
        return u"Переместить вниз";
    }
    if (standard == u"CustomizeForm") {
        return u"Изменить форму";
    }
    if (standard == u"Help") {
        return u"Справка";
    }
    if (standard == u"Print") {
        return u"Печать";
    }
    if (standard == u"CreateBasedOn") {
        return u"Создать на основании";
    }
    if (standard == u"GoTo") {
        return u"Перейти";
    }
    if (standard == u"Close") {
        return u"Закрыть";
    }
    if (standard == u"Refresh") {
        return u"Обновить";
    }
    // Команды панели таблицы: выгрузка адресует их путём
    // `Form.Item.<Таблица>.StandardCommand.<вид>`, а `<Title>` у кнопки нет —
    // без словаря подписью становился последний сегмент пути, и кнопки панели
    // назывались «Find» и «CancelSearch» (ADR-0216).  Подписи — из меню «Еще»
    // панели списка клиента 8.3.27 (ADR-0204, ADR-0213).
    if (standard == u"Find") {
        return u"Найти";
    }
    if (standard == u"CancelSearch") {
        return u"Отменить поиск";
    }
    if (standard == u"AdvancedSearch") {
        return u"Расширенный поиск";
    }
    if (standard == u"EndEdit") {
        return u"Закончить редактирование";
    }
    if (standard == u"SortAsc") {
        return u"Сортировать по возрастанию";
    }
    if (standard == u"SortDesc") {
        return u"Сортировать по убыванию";
    }
    // Команды заголовка и панели формы: кнопки без `<Title>` в записи базы
    // подписаны видом команды («ChangeHistory»), потому что словарь подписей
    // не знал этих видов.  Подписи — платформенные (ADR-0224).
    if (standard == u"ChangeHistory") {
        return u"История изменений";
    }
    if (standard == u"SetDeletionMark") {
        return u"Установить пометку удаления";
    }
    if (standard == u"Reread") {
        return u"Перечитать";
    }
    if (standard == u"UndoPosting") {
        return u"Отменить проведение";
    }
    if (standard == u"SelectAll") {
        return u"Выделить все";
    }
    return {};
}

// --------------------------- поля динамического списка ----

/// Вид поля в таблице полей динамического списка по имени ключа настроек:
/// `"FieldsMapItemId<N>"` — номер поля, `"FieldsMapItemName<N>"` — его имя,
/// `"FieldsMapItemSecondaryName<N>"` — представление стандартного поля
/// («Дата», «Номер», «Ссылка»).  У платформы есть и второй комплект ключей с
/// опечаткой — `"FiledsMapItemId<N>"`, `"FiledsMapItemName<N>"`; содержимое у
/// обоих одинаковое.  Возвращает номер N или -1, если ключ не из этой таблицы.
int dynamicListFieldKey(std::u16string_view key, std::u16string_view* kind) {
    constexpr std::u16string_view prefixes[] = {u"FieldsMapItem", u"FiledsMapItem"};
    std::u16string_view rest;
    for (const std::u16string_view prefix : prefixes) {
        if (key.starts_with(prefix)) {
            rest = key.substr(prefix.size());
            break;
        }
    }
    if (rest.empty()) {
        return -1;
    }
    constexpr std::u16string_view kinds[] = {u"SecondaryName", u"Id", u"Name"};
    for (const std::u16string_view candidate : kinds) {
        if (rest.starts_with(candidate)) {
            *kind = candidate;
            rest = rest.substr(candidate.size());
            break;
        }
    }
    if (rest.empty()) {
        return -1;
    }
    int index = 0;
    for (const char16_t ch : rest) {
        if (ch < u'0' || ch > u'9') {
            return -1;
        }
        index = index * 10 + static_cast<int>(ch - u'0');
        if (index > 4096) {
            return -1;
        }
    }
    return index;
}

/// Номер из записи значения настроек: `{"N",3}` — 3, иначе -1.
int numberRecordValue(const TextNode* value) {
    if (value == nullptr || !value->isList() || value->children.size() < 2) {
        return -1;
    }
    const TextNode* number = value->child(1);
    if (number == nullptr || !number->isInteger()) {
        return -1;
    }
    return toInt(number->toInteger());
}

/// Строка из записи значения настроек: `{"S","Number"}` — «Number».
std::u16string stringRecordValue(const TextNode* value) {
    if (value == nullptr || !value->isList() || value->children.size() < 2) {
        return {};
    }
    const TextNode* text = value->child(1);
    if (text == nullptr || !text->isString()) {
        return {};
    }
    return text->scalar();
}

/// Поля динамического списка.  Запись реквизита со списком хранит настройки
/// (`<Settings xsi:type="DynamicList">` в выгрузке) блоком `{0,<число
/// пар>,<ключ>,<значение>×N}`, а в нём — таблицу полей списка:
/// `"FieldsMapItemId<N>"` → `{"N",<номер>}` и `"FieldsMapItemName<N>"` →
/// `{"S","<имя>"}`.  Элемент формы адресует поле номером (`{2,{1},{53}}`), и
/// без этой таблицы путь колонки собирался из имени элемента:
/// `Список.ИтогоИзрасходовано` вместо `Список.СуммаИзрасходовано`, а у поля
/// «СпособОтраженияРасхожденийПредставление» (имя элемента совпадает с другой
/// колонкой списка) путь вёл на чужое поле.  Номер поля списка — не номер
/// колонки метаданных: у стандартных полей он читается из таблицы, поэтому
/// имя берётся здесь, а не из метаданных объекта (ADR-0220).
void readDynamicListFields(const TextNode& entry, Attribute* attribute) {
    if (attribute == nullptr) {
        return;
    }
    // Первые два поля блока настроек — служебные, во втором лежит число пар
    // «ключ, значение».
    const TextNode* settings = entry.child(14);
    if (settings == nullptr || !settings->isList() || settings->children.size() < 4) {
        return;
    }
    const int pairs = integerChild(*settings, 1);
    if (pairs <= 0 || pairs > 4096 ||
        settings->children.size() < 2 + static_cast<std::size_t>(pairs) * 2) {
        return;
    }
    struct Field {
        int id = -1;
        std::u16string name;
    };
    std::map<int, Field> fields;
    for (int index = 0; index < pairs; ++index) {
        const TextNode* key = settings->child(2 + static_cast<std::size_t>(index) * 2);
        const TextNode* value = settings->child(3 + static_cast<std::size_t>(index) * 2);
        if (key == nullptr || !key->isString()) {
            continue;
        }
        std::u16string_view kind;
        const int number = dynamicListFieldKey(key->scalar(), &kind);
        if (number < 0) {
            continue;
        }
        Field& field = fields[number];
        if (kind == u"Id") {
            field.id = numberRecordValue(value);
        } else if (kind == u"Name" && field.name.empty()) {
            field.name = stringRecordValue(value);
        }
    }
    for (const auto& [number, field] : fields) {
        static_cast<void>(number);
        if (field.id < 0 || field.name.empty()) {
            continue;
        }
        Attribute column;
        column.id = field.id;
        column.name = field.name;
        attribute->columns.push_back(std::move(column));
    }
}

/// Поля «Использовать всегда» из восьмого поля записи реквизита.  В
/// двоичной форме это `{0,<count>,<ссылка>…}`, где ссылка `{1,{<номер
/// колонки>}}` адресует колонку таблицы значений.  Выгрузка пишет те же
/// поля путями `Имя.Колонка`, поэтому модель хранит пути и не требует от
/// UI знать номера.  Ссылки на поля без колонки (например, настроек
/// динамического списка) и вложенные пути не раскрываются: подходящей
/// колонки для них в записи нет, а выдумывать её имя нельзя.
void readUseAlwaysFields(const TextNode& entry, Attribute* attribute) {
    if (attribute == nullptr) {
        return;
    }
    const TextNode* useAlways = entry.child(8);
    if (useAlways == nullptr || !useAlways->isList() ||
        useAlways->children.size() < 2) {
        return;
    }
    const int count = integerChild(*useAlways, 1);
    if (count <= 0 || count > 4096 ||
        useAlways->children.size() < 2 + static_cast<std::size_t>(count)) {
        return;
    }
    for (int index = 0; index < count; ++index) {
        const TextNode& reference =
            useAlways->children[2 + static_cast<std::size_t>(index)];
        if (!reference.isList() || reference.children.size() != 2) {
            continue;
        }
        const TextNode* kind = reference.child(0);
        const TextNode* path = reference.child(1);
        if (kind == nullptr || !kind->isInteger() || kind->toInteger() != 1 ||
            path == nullptr || !path->isList() || path->children.size() != 1) {
            continue;
        }
        const TextNode* columnNode = path->child(0);
        if (columnNode == nullptr || !columnNode->isInteger()) {
            continue;
        }
        const std::uint64_t columnId =
            static_cast<std::uint64_t>(columnNode->toInteger());
        for (const Attribute& column : attribute->columns) {
            if (column.id < 0 ||
                static_cast<std::uint64_t>(column.id) != columnId) {
                continue;
            }
            std::u16string fullPath = attribute->name + u"." + column.name;
            if (std::find(attribute->useAlwaysFields.begin(),
                          attribute->useAlwaysFields.end(),
                          fullPath) == attribute->useAlwaysFields.end()) {
                attribute->useAlwaysFields.push_back(std::move(fullPath));
            }
            break;
        }
    }
}

bool looksLikeForm(std::span<const std::uint8_t> payload) {
    const std::optional<std::u16string> decoded = metadata::cf::decodeText(payload);
    if (!decoded.has_value()) {
        return false;
    }
    const std::u16string_view text = trimView(*decoded);
    if (!hasFormPrefix(text)) {
        return false;
    }
    TextNode root;
    metadata::cf::TextError parseError;
    if (!metadata::cf::parseText(text, root, &parseError)) {
        return false;
    }
    return formFormatVersion(root) >= 0;
}

std::u16string mainAttributeName(std::u16string_view objectKind) {
    // У отчёта автоматический реквизит формы называется `Отчет`, у остальных
    // видов — `Объект`: в 25 формах `Reports` выгрузки УТ 11.5.22 корень
    // `Отчет` встречается 40 раз, а `Объект` — ни разу; в формах документов,
    // справочников и обработок — наоборот (ADR-0228).
    if (v8::base::equalsIgnoreCase(objectKind, u"Report") ||
        v8::base::equalsIgnoreCase(objectKind, u"Отчет")) {
        return u"Отчет";
    }
    return u"Объект";
}

/// Переименование корня пути главного реквизита: двоичная запись собирает пути
/// от `Объект.` (так главный реквизит называется у документа, справочника и
/// обработки), а у отчёта его имя — `Отчет` (ADR-0228).
void renameMainAttributeRoot(std::vector<Item>* items, std::u16string_view root) {
    constexpr std::u16string_view from = u"Объект.";
    for (Item& item : *items) {
        if (item.dataPath.starts_with(from)) {
            item.dataPath =
                std::u16string(root) + u"." + item.dataPath.substr(from.size());
        }
        renameMainAttributeRoot(&item.children, root);
    }
}

bool parseForm(std::span<const std::uint8_t> payload, Form* form,
               std::u16string* error, std::u16string_view objectKind) {
    const auto fail = [error](std::u16string_view message) {
        if (error != nullptr) {
            *error = std::u16string(message);
        }
        return false;
    };
    if (form == nullptr) {
        return fail(u"Не передан получатель формы.");
    }
    *form = Form();
    // Вид владельца нужен разбору путей: стандартные реквизиты записаны
    // отрицательными кодами, и имя кода зависит от вида объекта (ADR-0226).
    form->object.kind = std::u16string(objectKind);

    const std::optional<std::u16string> decoded = metadata::cf::decodeText(payload);
    if (!decoded.has_value() || decoded->empty()) {
        return fail(u"Не удалось декодировать форму.");
    }

    TextNode root;
    metadata::cf::TextError parseError;
    if (!metadata::cf::parseText(*decoded, root, &parseError)) {
        return fail(u"Не удалось разобрать форму: " + parseError.toString());
    }

    const int formatVersion = formFormatVersion(root);
    if (formatVersion < 0) {
        return fail(u"Неизвестный формат формы: ожидался корневой элемент "
                    u"управляемой формы (2, 3 или 4).");
    }
    form->formatVersion = formatVersion;

    const TextNode* header = root.child(1);
    if (header == nullptr || !header->isList()) {
        return fail(u"В форме отсутствует заголовок (элемент 2).");
    }

    // Положение командной панели формы: семнадцатое поле заголовка —
    // 0 None, 1 Auto (по умолчанию), 2 Top, 3 Bottom.
    if (const TextNode* location = header->child(17)) {
        if (location->isInteger()) {
            const int value = toInt(location->toInteger());
            if (value >= 0 && value <= 3) {
                form->commandBarLocation = value;
            }
        }
    }

    // Заголовок окна: девятое поле заголовка — «Автозаголовок» (0 — false,
    // 1 — значение по умолчанию), десятое — собственный заголовок формы.
    if (const TextNode* autoTitle = header->child(9)) {
        if (autoTitle->isInteger()) {
            form->autoTitle = autoTitle->toInteger() != 0;
        }
    }
    if (const TextNode* title = header->child(10)) {
        form->title = localizedText(*title);
    }

    if (const TextNode* module = root.child(2)) {
        if (module->isScalar()) {
            form->moduleText = module->scalar();
        }
    }

    // События самой формы: запись набора обработчиков лежит среди полей
    // заголовка (`{n,(GUID,"процедура")×n,1,0,…}`), на месте, которое зависит
    // от вида формы, — поэтому ищется по форме записи (замер ADR-0191).
    v8::metadata::readFormEvents(*header, &form->events);

    // Вертикальная прокрутка формы — 0 auto, 1 use, 2 useIfNecessary,
    // 3 useWithoutStretch.  Позиция не фиксированная: заголовок заканчивается
    // блоком из 24 полей, и код прокрутки стоит в нём дважды — за 19 и за 9
    // полей до конца (замер ADR-0198: 24 формы УТ 11.5.22 длиной 52…76, форма
    // из одной `<VerticalScroll>` в сериализации платформы и шаблон пустой
    // формы).  У формы длиной 64 поля это 45 и 55 — прежнее «поле 55» было
    // верно только для такой длины.  Читается второе поле: заданное значение
    // платформа пишет в оба.  Заголовок короче блока или поле не число —
    // «авто».  У форм
    // версии 3 (старая платформа) блок не измерен, поэтому прокрутка у них —
    // «авто»; поля 9, 10 и 17 у обеих версий на одних местах.
    if (form->formatVersion >= 4 && header->children.size() > 23) {
        if (const TextNode* scroll = header->child(header->children.size() - 9)) {
            if (scroll->isInteger()) {
                form->verticalScroll = scrollPolicyFromCode(toInt(scroll->toInteger()));
            }
        }
    }

    // Элементы формы — прямые дочерние элементы заголовка формы.
    for (const TextNode& child : header->children) {
        if (isItemNode(child)) {
            form->items.push_back(parseItem(child, false, formatVersion));
        }
    }
    // На случай нестандартной вложенности: ищем список, состоящий из элементов.
    if (form->items.empty()) {
        for (const TextNode& child : header->children) {
            if (!child.isList() || child.children.empty()) {
                continue;
            }
            std::size_t itemCount = 0;
            for (const TextNode& nested : child.children) {
                if (isItemNode(nested)) {
                    ++itemCount;
                }
            }
            if (itemCount == 0) {
                continue;
            }
            for (const TextNode& nested : child.children) {
                if (isItemNode(nested)) {
                    form->items.push_back(parseItem(nested, false, formatVersion));
                }
            }
            break;
        }
    }

    markCommandBarButtons(&form->items, -1);
    {
        std::vector<std::pair<int, std::u16string>> names;
        collectItemNames(form->items, &names);
        resolveCommandSourceItems(&form->items, names);
    }
    // Виды групп приводятся к модели выгрузки: в двоичной записи командные
    // панели и подменю — группы своих видов, а выгрузка пишет подменю кнопкой
    // (`<Popup>`), автокомандную панель — `AutoCommandBar`, а командную —
    // группой вида 9.  Числа замерены на 40 формах `Documents` УТ 11.5.22:
    // 124 подменю, 46 автопанелей и 10 командных панелей — по три вида на
    // каждый код (0, 1 и 9), и других групп с этими видами нет (ADR-0220).
    alignGroupKinds(&form->items);

    // Реквизиты формы: первые два элемента раздела — служебные, записи идут
    // с третьего.  Заголовок реквизита лежит четвёртым элементом записи
    // (["1","0"] — без заголовка, ["1","1",["ru","…"]] — с ним).
    if (const TextNode* attributes = root.child(3)) {
        if (attributes->isList()) {
            for (std::size_t i = 2; i < attributes->children.size(); ++i) {
                const TextNode* entry = attributes->child(i);
                if (entry == nullptr || !entry->isList()) {
                    continue;
                }
                Attribute attribute;
                attribute.name = findName(*entry, 2);
                if (attribute.name.empty()) {
                    continue;
                }
                // Номер реквизита: первый элемент записи — {12}; на него
                // ссылаются поля и таблицы (`{1,{12}}`).
                attribute.id = pathRecordId(entry->child(1));
                attribute.kind = typePatternKind(entry->child(5));
                attribute.typeGuid = typePatternGuid(entry->child(5));
                attribute.isMain = integerChild(*entry, 10) != 0;
                // Динамический список записан ссылкой на встроенный тип
                // платформы; подсказка та же, что у XML-выгрузки, — по ней
                // раскладка отличает список от таблицы значений (ADR-0203).
                if (attribute.typeGuid == kDynamicListTypeGuid) {
                    attribute.typeHint = u"cfg:DynamicList";
                    // Поля списка перечислены в блоке настроек реквизита:
                    // элемент формы адресует их номером, а имя знает только
                    // эта таблица (ADR-0220).
                    readDynamicListFields(*entry, &attribute);
                }
                if (attribute.typeGuid == kStandardPeriodTypeGuid) {
                    // Стандартный период: состав полей задаёт платформа, в
                    // записи реквизита их нет (ADR-0220).
                    detail::fillStandardPeriodColumns(&attribute);
                }
                if (attribute.typeGuid == kSettingsComposerTypeGuid) {
                    // Компоновщик настроек: поле адресует настройку номером,
                    // имени в записи формы нет (ADR-0227).
                    detail::fillSettingsComposerColumns(&attribute);
                }
                if (attribute.typeGuid == kValueListTypeGuid) {
                    // Список значений: колонки «Значение», «Представление» и
                    // «Пометка» адресуются номерами (ADR-0229).
                    detail::fillValueListColumns(&attribute);
                }
                // Колонки реквизита-таблицы значений: счётчик — тринадцатое
                // поле записи, сами колонки идут следом.  Подписи колонок 1С
                // выводит по их синонимам, а не по именам.
                const int columnCount = integerChild(*entry, 13);
                if (columnCount > 0 && columnCount <= 1024 &&
                    entry->children.size() >= 14 + static_cast<std::size_t>(columnCount)) {
                    for (int index = 0; index < columnCount; ++index) {
                        const TextNode* columnEntry =
                            entry->child(14 + static_cast<std::size_t>(index));
                        if (columnEntry == nullptr || !columnEntry->isList()) {
                            continue;
                        }
                        Attribute column;
                        column.name = findName(*columnEntry, 2);
                        if (column.name.empty()) {
                            continue;
                        }
                        // Номер колонки записан целым числом, а не списком.
                        column.id = integerChild(*columnEntry, 1);
                        if (const TextNode* columnTitle = columnEntry->child(4)) {
                            std::u16string text;
                            if (localizedRecord(*columnTitle, &text)) {
                                column.synonym = std::move(text);
                            }
                        }
                        column.kind = typePatternKind(columnEntry->child(5));
                        column.typeGuid = typePatternGuid(columnEntry->child(5));
                        attribute.columns.push_back(std::move(column));
                    }
                }
                if (const TextNode* title = entry->child(4)) {
                    std::u16string text;
                    if (localizedRecord(*title, &text)) {
                        attribute.synonym = std::move(text);
                    } else {
                        attribute.synonym = localizedText(*entry);
                    }
                } else {
                    attribute.synonym = localizedText(*entry);
                }
                readUseAlwaysFields(*entry, &attribute);
                form->attributes.push_back(std::move(attribute));
            }
        }
    }

    // Команды формы: тот же служебный префикс раздела.  У записи команды
    // первым идёт {идентификатор, GUID коллекции}, имя — сразу за ссылкой.
    if (const TextNode* commands = root.child(5)) {
        if (commands->isList()) {
            for (std::size_t i = 2; i < commands->children.size(); ++i) {
                const TextNode* entry = commands->child(i);
                if (entry == nullptr || !entry->isList() || entry->children.size() < 2) {
                    continue;
                }
                const TextNode* reference = entry->child(1);
                if (reference == nullptr || !reference->isList()) {
                    continue;
                }
                Command command;
                command.id = referenceId(entry->child(1));
                // Коллекция команд — второй элемент той же ссылки: по паре
                // `{номер, GUID}` кнопка находит свою команду (ADR-0217).
                if (reference->children.size() > 1 && reference->children[1].isGuid()) {
                    command.collectionGuid = reference->children[1].normalizedGuid();
                }
                command.name = findName(*entry, 2);
                if (command.name.empty()) {
                    continue;
                }
                command.synonym = localizedText(*entry);
                // Обработчик команды — восьмое поле записи (сразу после
                // блока контекстного меню): у шаблона платформы на этом
                // месте стоит имя процедуры (`{"ACTION"}`).
                if (const TextNode* action = entry->child(8);
                    action != nullptr && action->isScalar()) {
                    command.action = action->scalar();
                }
                // Картинку команды читает тот же разбор, что у кнопки: у
                // кнопки с Representation=Picture её записи нет, платформа
                // берёт рисунок у команды.
                Item pictureProbe;
                readPicture(*entry, &pictureProbe);
                command.picture = pictureProbe.picture;
                command.pictureTransparent = pictureProbe.pictureTransparent;
                form->commands.push_back(std::move(command));
            }
        }
    }

    // Колонки динамического списка адресуются номером, а не путём: без пути
    // раскладка не подпишет их и не отбросит элемент без поля списка.
    linkDynamicListColumns(*form, &form->items);
    // Пути, привязанные к элементам и колонкам самой формы: номер элемента в
    // `Items.#<номер>.CurrentData.<поле>` и номер дополнительной колонки в
    // `Объект.<ТЧ>.#<номер>` заменяются именами (ADR-0219).
    {
        std::map<std::u16string, std::map<int, std::u16string>> additionalColumns;
        if (const TextNode* attributes = root.child(3)) {
            collectAdditionalColumns(*attributes, &additionalColumns);
        }
        std::unordered_map<int, const Item*> itemsById;
        collectItemIds(form->items, &itemsById);
        resolvePathMarkers(*form, &form->items, itemsById, additionalColumns);
    }
    // Стандартные реквизиты объекта в путях: код раскрывается именем по виду
    // владельца формы (ADR-0226).
    resolveStandardObjectSegments(*form, &form->items);
    // Корни путей, адресованные номером реквизита формы (`#attr3`): имя берётся
    // из раздела реквизитов, который прочитан выше (ADR-0229).
    resolveFormAttributeRoots(*form, &form->items);
    // Подписи полей и заголовки колонок таблиц значений берутся из реквизитов
    // формы — их записи прочитаны выше.
    applyFormAttributesToItems(*form, &form->items, false);
    // Подписи кнопок — из команд формы: кнопка хранит номер команды, а не
    // текст, поэтому без разрешения ссылок командная панель пуста.
    applyCommandReferences(form);
    // Главный реквизит формы называется по-разному: у отчёта это `Отчет`, а не
    // `Объект`.  Двоичная запись адресует его без имени (`{2,{1},{0,guid}}`),
    // поэтому пути собираются от `Объект.`, а корень переименовывается
    // последним проходом — после всех проходов, которые его читают (ADR-0228).
    if (const std::u16string main = mainAttributeName(form->object.kind);
        !main.empty() && main != u"Объект") {
        renameMainAttributeRoot(&form->items, main);
    }

    if (form->items.empty() && form->moduleText.empty()) {
        return fail(u"Форма не содержит элементов.");
    }
    return true;
}

std::u16string scrollPolicyWord(ScrollPolicy value) {
    switch (value) {
    case ScrollPolicy::Use:
        return u"use";
    case ScrollPolicy::UseIfNecessary:
        return u"useIfNecessary";
    case ScrollPolicy::UseWithoutStretch:
        return u"useWithoutStretch";
    default:
        return u"auto";
    }
}

int scrollPolicyCode(ScrollPolicy value) {
    switch (value) {
    case ScrollPolicy::Use:
        return 1;
    case ScrollPolicy::UseIfNecessary:
        return 2;
    case ScrollPolicy::UseWithoutStretch:
        return 3;
    default:
        return 0;
    }
}

ScrollPolicy scrollPolicyFromCode(int code) {
    switch (code) {
    case 1:
        return ScrollPolicy::Use;
    case 2:
        return ScrollPolicy::UseIfNecessary;
    case 3:
        return ScrollPolicy::UseWithoutStretch;
    default:
        return ScrollPolicy::Auto;
    }
}

bool scrollPolicyFromWord(std::u16string_view word, ScrollPolicy* value) {
    if (value == nullptr) {
        return false;
    }
    if (word == u"auto") {
        *value = ScrollPolicy::Auto;
        return true;
    }
    if (word == u"use") {
        *value = ScrollPolicy::Use;
        return true;
    }
    if (word == u"useIfNecessary") {
        *value = ScrollPolicy::UseIfNecessary;
        return true;
    }
    if (word == u"useWithoutStretch") {
        *value = ScrollPolicy::UseWithoutStretch;
        return true;
    }
    return false;
}

std::u16string scrollPolicyTitle(ScrollPolicy value) {
    switch (value) {
    case ScrollPolicy::Use:
        return u"Использовать";
    case ScrollPolicy::UseIfNecessary:
        return u"При необходимости";
    case ScrollPolicy::UseWithoutStretch:
        return u"Без растягивания";
    default:
        return u"Авто";
    }
}

std::u16string commandBarLocationWord(int code) {
    switch (code) {
    case 0:
        return u"None";
    case 2:
        return u"Top";
    case 3:
        return u"Bottom";
    default:
        // «Авто» платформа не пишет: тег снимается.
        return {};
    }
}

bool commandBarLocationFromWord(std::u16string_view word, int* code) {
    if (code == nullptr) {
        return false;
    }
    if (word == u"None") {
        *code = 0;
        return true;
    }
    if (word == u"Auto") {
        *code = 1;
        return true;
    }
    if (word == u"Top") {
        *code = 2;
        return true;
    }
    if (word == u"Bottom") {
        *code = 3;
        return true;
    }
    return false;
}

std::u16string commandBarLocationTitle(int code) {
    switch (code) {
    case 0:
        return u"Нет";
    case 2:
        return u"Сверху";
    case 3:
        return u"Снизу";
    default:
        return u"Авто";
    }
}

std::u16string itemTypeTitle(ItemType type) {
    switch (type) {
    case ItemType::Group:
        return u"Группа";
    case ItemType::Field:
        return u"Поле";
    case ItemType::Button:
        return u"Кнопка";
    case ItemType::Table:
        return u"Таблица";
    case ItemType::Decoration:
        return u"Декорация";
    case ItemType::Column:
        return u"Колонка";
    case ItemType::Search:
        return u"Строка поиска";
    case ItemType::AutoCommandBar:
        return u"Командная панель";
    case ItemType::Other:
        break;
    }
    return u"Прочее";
}

std::u16string fieldKindTitle(FieldKind kind) {
    switch (kind) {
    case FieldKind::Label:
        return u"Надпись";
    case FieldKind::Input:
        return u"Поле ввода";
    case FieldKind::CheckBox:
        return u"Флажок";
    case FieldKind::Picture:
        return u"Поле картинки";
    case FieldKind::RadioButton:
        return u"Переключатель";
    case FieldKind::SpreadSheetDocument:
        return u"Табличный документ";
    case FieldKind::TextDocument:
        return u"Текстовый документ";
    case FieldKind::Calendar:
        return u"Календарь";
    case FieldKind::ProgressBar:
        return u"Индикатор";
    case FieldKind::TrackBar:
        return u"Полоса прокрутки";
    case FieldKind::Chart:
        return u"Диаграмма";
    case FieldKind::GraphicalSchema:
        return u"Графическая схема";
    case FieldKind::HTMLDocument:
        return u"HTML-документ";
    case FieldKind::FormattedDocument:
        return u"Форматированный документ";
    case FieldKind::Planner:
        return u"Планировщик";
    case FieldKind::PDFDocument:
        return u"PDF-документ";
    case FieldKind::Unknown:
        break;
    }
    return u"Поле";
}

std::u16string groupKindTitle(int groupKind) {
    switch (groupKind) {
    case 9:
        return u"Командная панель";
    case 6:
        return u"Группа кнопок";
    case 8:
        return u"Контекстное меню";
    case 2:
        return u"Группа колонок";
    case 1:
        return u"Подменю";
    case 3:
        return u"Страницы";
    case 4:
        return u"Страница";
    case 5:
        return u"Обычная группа";
    default:
        return u"Группа";
    }
}

std::u16string itemKindTitle(const Item& item) {
    if (item.type == ItemType::Group) {
        return groupKindTitle(item.groupKind);
    }
    if (item.type == ItemType::Field) {
        return fieldKindTitle(item.fieldKind);
    }
    // Подменю двоичной формы — группа вида 1, выгрузки — `<Popup>`, который
    // разбирается в `Button` с `popup`.  Платформа называет такой элемент
    // «Подменю», поэтому дерево, панель свойств и таблица раскладки не зависят
    // от источника формы (ADR-0215).
    if (item.type == ItemType::Button && item.popup) {
        return u"Подменю";
    }
    return itemTypeTitle(item.type);
}

std::u16string itemEventTag(const Item& item) {
    switch (item.type) {
    case ItemType::Field:
        // Поле: вид определяется `FieldKind` — он и лежит в записи элемента
        // шестым полем, по которому GUID-ы событий и измерены (ADR-0191).
        switch (item.fieldKind) {
        case FieldKind::Label:
            return u"LabelField";
        case FieldKind::Input:
            return u"InputField";
        case FieldKind::CheckBox:
            return u"CheckBoxField";
        case FieldKind::Picture:
            return u"PictureField";
        case FieldKind::RadioButton:
            return u"RadioButtonField";
        case FieldKind::SpreadSheetDocument:
            return u"SpreadSheetDocumentField";
        case FieldKind::TextDocument:
            return u"TextDocumentField";
        case FieldKind::Calendar:
            return u"CalendarField";
        case FieldKind::ProgressBar:
            return u"ProgressBarField";
        case FieldKind::TrackBar:
            return u"TrackBarField";
        case FieldKind::Chart:
            return u"ChartField";
        case FieldKind::GraphicalSchema:
            return u"GraphicalSchemaField";
        case FieldKind::HTMLDocument:
            return u"HTMLDocumentField";
        case FieldKind::FormattedDocument:
            return u"FormattedDocumentField";
        case FieldKind::Planner:
            return u"PlannerField";
        case FieldKind::PDFDocument:
            return u"PDFDocumentField";
        case FieldKind::Unknown:
            return std::u16string();
        }
        return std::u16string();
    case ItemType::Decoration:
        // У декорации вида в записи два: картинка и надпись, у каждой свой
        // набор событий (`Click`, `URLProcessing`).
        return item.pictureDecoration ? u"PictureDecoration" : u"LabelDecoration";
    case ItemType::Group:
        // События измерены только у группы страниц (`OnCurrentPageChange`);
        // у обычной группы, страницы и группы кнопок наборов в корпусе нет.
        return item.groupKind == 3 ? u"Pages" : std::u16string();
    case ItemType::Table:
        return u"Table";
    case ItemType::Button:
    case ItemType::Column:
    case ItemType::Search:
    case ItemType::AutoCommandBar:
    case ItemType::Other:
        break;
    }
    return std::u16string();
}

bool itemEventsMeasured(const Item& item) {
    if (item.events.empty()) {
        return true;
    }
    const std::u16string tag = itemEventTag(item);
    if (tag.empty()) {
        return false;
    }
    for (const EventBinding& binding : item.events) {
        if (v8::metadata::formEventGuid(tag, binding.name, false).empty()) {
            return false;
        }
    }
    return true;
}

std::vector<EventBinding> formEventsForPanel(const Form& form) {
    // Назначенные обработчики — в порядке записи формы: платформа дописывает
    // новое событие последним, и панель показывает тот же порядок (ADR-0195).
    std::vector<EventBinding> rows = form.events;
    for (const std::u16string& name : v8::metadata::formEventNamesForTag(u"Form")) {
        bool assigned = false;
        for (const EventBinding& binding : form.events) {
            if (v8::base::equalsIgnoreCase(binding.name, name)) {
                assigned = true;
                break;
            }
        }
        if (!assigned) {
            rows.push_back(EventBinding{name, std::u16string()});
        }
    }
    return rows;
}

bool formEventsMeasured(const Form& form) {
    for (const EventBinding& binding : form.events) {
        if (v8::metadata::formEventGuid(u"Form", binding.name, false).empty()) {
            return false;
        }
    }
    return true;
}

bool isDynamicListTable(const Form& form, const Item& table) {
    if (table.type != ItemType::Table) {
        return false;
    }
    // XML-выгрузка ссылается на реквизит путём (`<DataPath>Список</DataPath>`),
    // двоичная форма — номером реквизита в записи пути `{1,{1}}`, поэтому
    // таблица ищется по тому ключу, который у неё есть (ADR-0206).
    for (const Attribute& attribute : form.attributes) {
        const bool matches = !table.dataPath.empty()
                                 ? v8::base::equalsIgnoreCase(attribute.name, table.dataPath)
                                 : attribute.id >= 0 && attribute.id == table.attributeId;
        if (!matches) {
            continue;
        }
        // Тип реквизита пишет выгрузка формы (`<v8:Type>cfg:DynamicList</v8:Type>`),
        // а двоичная запись — ссылкой на встроенный тип; разбор приводит оба
        // случая к одной подсказке.
        return attribute.typeHint == u"cfg:DynamicList";
    }
    return false;
}

bool isServiceItem(const Item& item) {
    if (item.type == ItemType::AutoCommandBar) {
        return true;
    }
    if (item.type == ItemType::Group && item.groupKind == 8) {
        return true;
    }
    if (item.name.find(u"КонтекстноеМеню") != std::u16string::npos) {
        return true;
    }
    const auto endsWith = [](const std::u16string& text, std::u16string_view suffix) {
        return text.size() >= suffix.size() &&
               text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    if (endsWith(item.name, u"РасширеннаяПодсказка") || endsWith(item.name, u"ExtendedTooltip")) {
        return true;
    }
    // Декорация без подписи — обычно служебная запись («РасширеннаяПодсказка»
    // подсказки поля), но у декорации-картинки подписи нет по природе: значок
    // «Внимание», «Документ проведен» 1С рисует именно ею, и рисунок у него из
    // конфигурации.  Такую декорацию показываем (ADR-0141).
    return item.type == ItemType::Decoration && item.title.empty() && item.picture.empty();
}

} // namespace v8::form
