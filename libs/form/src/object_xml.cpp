#include "v8/form/form.h"

#include "v8/base/string_utils.h"
#include "v8/xml/document.h"
#include "v8/xml/node.h"

#include <memory>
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

/// Признак многострочного реквизита: `<MultiLine>true</MultiLine>` стоит в
/// описании реквизита документа, а не в форме.
bool boolOf(const Node* node, std::u16string_view name, bool fallback) {
    const Node* child = elementChild(node, name);
    if (child == nullptr) {
        return fallback;
    }
    const std::u16string text = child->textContent();
    return text == u"true" || text == u"1";
}

/// Длина строки из `<v8:StringQualifiers>`; -1 — квалификатора нет.  Ноль
/// означает строку неограниченной длины — её 1С рисует многострочным полем.
int stringLength(const Node* type) {
    const Node* qualifiers = elementChild(type, u"StringQualifiers");
    if (qualifiers == nullptr) {
        return -1;
    }
    const Node* length = elementChild(qualifiers, u"Length");
    if (length == nullptr) {
        return -1;
    }
    int value = 0;
    for (const char16_t ch : length->textContent()) {
        if (ch < u'0' || ch > u'9') {
            break;
        }
        value = value * 10 + static_cast<int>(ch - u'0');
    }
    return value;
}

/// Тип значения по первой записи `<v8:Type>`.  У составного типа платформа
/// пишет несколько записей; для вида поля важна первая — так «Комментарий»
/// (строка + пользователь) остаётся строкой, а «Подразделение» (ссылка +
/// строка) — ссылкой.
ValueKind kindOfType(std::u16string_view typeName, int stringLengthValue) {
    return valueKindFromTypeName(typeName, stringLengthValue);
}

ObjectAttribute parseAttribute(const Node* node) {
    ObjectAttribute attribute;
    // Выгрузка метаданных держит свойства реквизита во вложенном
    // `<Properties>`, а вложенные реквизиты табличной части — в
    // `<ChildObjects><Attribute>`; в форме те же данные лежат по-другому.
    const Node* properties = elementChild(node, u"Properties");
    const Node* source = properties != nullptr ? properties : node;
    attribute.guid = node->attributeValue(u"uuid");
    attribute.name = elementText(source, u"Name");
    attribute.synonym = localized(elementChild(source, u"Synonym"));
    attribute.multiLine = boolOf(source, u"MultiLine", false);
    if (const Node* type = elementChild(source, u"Type")) {
        for (const std::unique_ptr<Node>& child : type->children()) {
            // Тип может быть записан как `<v8:Type>` или, у определяемого
            // типа, как `<v8:TypeSet>`: оба варианта задают вид значения.
            if (child->kind() != xml::NodeKind::Element ||
                (child->localName() != u"Type" &&
                 child->localName() != u"TypeSet")) {
                continue;
            }
            attribute.typeName = child->textContent();
            break;
        }
        const Node* stringType = elementChild(source, u"Type");
        attribute.kind = kindOfType(attribute.typeName, stringLength(stringType));
    }
    if (const Node* columns = elementChild(node, u"ChildObjects")) {
        for (const std::unique_ptr<Node>& child : columns->children()) {
            if (child->kind() == xml::NodeKind::Element &&
                child->localName() == u"Attribute") {
                attribute.columns.push_back(parseAttribute(child.get()));
            }
        }
    }
    return attribute;
}

std::u16string lastSegment(std::u16string_view path) {
    const std::size_t dot = path.find_last_of(u'.');
    return std::u16string(dot == std::u16string_view::npos ? path : path.substr(dot + 1));
}

const ObjectAttribute* findAttribute(const std::vector<ObjectAttribute>& list,
                                     std::u16string_view name) {
    // Двоичная форма адресует реквизиты UUID, XML-выгрузка — именем.  Оба
    // ключа равноправны: в DataPath двоичной формы стоит `Объект.<guid>`.
    for (const ObjectAttribute& attribute : list) {
        if (v8::base::equalsIgnoreCase(attribute.name, name) ||
            (!attribute.guid.empty() && v8::base::equalsIgnoreCase(attribute.guid, name))) {
            return &attribute;
        }
    }
    return nullptr;
}

/// Метаданные объекта-цели по строке типа реквизита.  У составного типа
/// строка перечисляет несколько видов через запятую («СправочникСсылка.Банки,
/// ДокументСсылка.…»), поэтому запись ищется вхождением: сравнение целиком не
/// нашло бы ни один вид составного типа.
const ObjectReference* findReference(const ObjectInfo& info,
                                    std::u16string_view typeName) {
    if (typeName.empty()) {
        return nullptr;
    }
    const std::u16string folded = v8::base::foldCase(typeName);
    for (const ObjectReference& reference : info.references) {
        if (reference.typeName.empty()) {
            continue;
        }
        if (folded.find(v8::base::foldCase(reference.typeName)) != std::u16string::npos) {
            return &reference;
        }
    }
    return nullptr;
}

void applyToItem(const ObjectAttribute& attribute, Item* item) {
    if (item->synonym.empty() && !attribute.synonym.empty()) {
        item->synonym = attribute.synonym;
    }
    if (item->valueKind == ValueKind::Unknown) {
        item->valueKind = attribute.kind;
    }
    if (attribute.multiLine || attribute.kind == ValueKind::UnlimitedString) {
        item->multiLine = true;
    }
}

/// Колонка динамического списка: путь `Список.СуммаОтклонено` ссылается не на
/// реквизит объекта, а на поле списка.  Платформа подписывает такую колонку
/// синонимом реквизита с тем же именем, если у элемента нет своего `<Title>`
/// (замер ADR-0203: шапка списка авансовых отчетов).
void applyListColumn(const ObjectInfo& info, Item* item, std::u16string_view listRoot) {
    if (listRoot.empty() || item->dataPath.empty()) {
        return;
    }
    const std::u16string prefix = std::u16string(listRoot) + u".";
    if (item->dataPath.size() <= prefix.size() ||
        !item->dataPath.starts_with(prefix)) {
        return;
    }
    const std::u16string field = lastSegment(item->dataPath);
    if (const ObjectAttribute* attribute = findAttribute(info.attributes, field)) {
        applyToItem(*attribute, item);
    }
}

/// Приставка отрезка итога колонки табличной части: двоичная запись ставит
/// перед номером поля-итога `101000000`, и разбор формы помечает такой
/// отрезок `@` (`Объект.Товары.@<GUID колонки>`).  Выгрузка пишет итог как
/// `Total<Имя колонки>` — `Объект.Товары.TotalСуммаПоДокументу` (ADR-0219).
constexpr std::u16string_view kTotalSegmentMark = u"@";

/// Вложенный реквизит ссылочного поля (`Объект.Услуги.Номенклатура.Code`):
/// стандартный реквизит записан номером (`{-2}` — `Code`, `{-3}` —
/// `Description`), обычный — GUID-ом.  Имя обычного реквизита в метаданных
/// объекта не лежит (это реквизит другого объекта), но его знает имя элемента
/// формы: у поля внутри таблицы оно склеено из имени таблицы, колонки и
/// реквизита — `Услуги` + `Номенклатура` + `ЕдиницаИзмерения`.  Замер формы
/// «АктВыполненныхРабот» УТ 11.5.22 (ADR-0219).
std::u16string nestedSegmentName(const std::u16string& itemName,
                                 const std::u16string& columnName,
                                 std::u16string_view segment) {
    if (segment == u"-2") {
        return u"Code";
    }
    if (segment == u"-3") {
        return u"Description";
    }
    if (segment.size() == 36 && segment.find(u'-') != std::u16string_view::npos &&
        !columnName.empty()) {
        const std::u16string foldedItem = v8::base::foldCase(itemName);
        const std::u16string foldedColumn = v8::base::foldCase(columnName);
        const std::size_t found = foldedItem.find(foldedColumn);
        if (found != std::u16string::npos) {
            const std::u16string tail = itemName.substr(found + columnName.size());
            if (tail == u"Код") {
                return u"Code";
            }
            if (tail == u"Наименование") {
                return u"Description";
            }
            if (!tail.empty()) {
                return tail;
            }
        }
    }
    return std::u16string(segment);
}

/// Вложенный реквизит поля ссылочного типа (`Объект.Банк.Город`): в двоичной
/// записи оба отрезка — GUID-ы реквизитов, своего и чужого объекта, поэтому имя
/// второго есть только в метаданных объекта-цели.  Стандартные реквизиты
/// записаны номерами, и их имена зависят от вида цели: `-2` — `Code` у
/// справочника и `Number` у документа, `-3` — `Description` и `Date`.  Замер
/// 40 форм `Catalogs` УТ 11.5.22: 60 путей `Объект.<реквизит>.<вложенный>`, из
/// которых разрешаются все 60 (ADR-0227).  `root` — корень главного реквизита
/// вместе с точкой (`Объект.` либо `Отчет.`, ADR-0228).
void applyNestedReferencePath(const ObjectInfo& info, Item* item,
                              const ObjectAttribute& attribute,
                              std::u16string_view segment,
                              std::u16string_view root) {
    const ObjectReference* reference = findReference(info, attribute.typeName);
    if (reference == nullptr || attribute.name.empty()) {
        return;
    }
    const bool catalog = v8::base::equalsIgnoreCase(reference->kind, u"Catalog") ||
                         v8::base::equalsIgnoreCase(reference->kind, u"Справочник");
    std::u16string name;
    if (segment == u"-2") {
        name = catalog ? u"Code" : u"Number";
    } else if (segment == u"-3") {
        name = catalog ? u"Description" : u"Date";
    } else if (const ObjectAttribute* nested =
                   findAttribute(reference->attributes, segment)) {
        name = nested->name;
    }
    if (!name.empty()) {
        item->dataPath = std::u16string(root) + attribute.name + u"." + name;
    }
}

/// Путь к данным поля объекта: двоичная запись адресует реквизиты UUID
/// (`Объект.c88d49ac-…`), стандартные реквизиты — номерами (`Объект.Code`,
/// `Объект.Description`, `-2` у колонки табличной части), а выгрузка пишет
/// их именами (`Объект.ОплатаПоставщикам`, `Объект.Number`, `Объект.Date`,
/// `Объект.Товары.LineNumber`).  Имена берутся из описания объекта, поэтому
/// перенос делается здесь, после разбора: разбор формы от метаданных не
/// зависит (ADR-0218).  В модели путь становится таким же, как у выгрузки, —
/// панель свойств показывает «Объект.ОплатаПоставщикам», а не UUID.
/// `root` — корень главного реквизита вместе с точкой: `Объект.` у документа,
/// справочника и обработки, `Отчет.` у отчёта (ADR-0228).
void applyObjectPathNames(const ObjectInfo& info, Item* item,
                          std::u16string_view root,
                          std::u16string* target = nullptr) {
    // `target` — путь, отличный от DataPath: тем же правилом раскрывается
    // `<TitleDataPath>` (ADR-0233).
    std::u16string& pathText = target != nullptr ? *target : item->dataPath;
    if (!pathText.starts_with(root)) {
        return;
    }
    const std::u16string_view rest =
        std::u16string_view(pathText).substr(root.size());
    std::vector<std::u16string_view> segments;
    std::size_t start = 0;
    for (;;) {
        const std::size_t dot = rest.find(u'.', start);
        segments.push_back(rest.substr(start, dot == std::u16string_view::npos
                                                 ? std::u16string_view::npos
                                                 : dot - start));
        if (dot == std::u16string_view::npos) {
            break;
        }
        start = dot + 1;
    }
    if (segments.empty() || segments.size() > 3) {
        return;
    }
    const bool document = v8::base::equalsIgnoreCase(info.kind, u"Document") ||
                          v8::base::equalsIgnoreCase(info.kind, u"Документ");
    if (segments.size() == 1) {
        const std::u16string_view key = segments[0];
        // Стандартные реквизиты объекта.  Двоичная запись пишет их так же,
        // как у справочника («Code», «Description»), а выгрузка называет
        // реквизиты документа «Number» и «Date»; номера -2 и -3 встречаются
        // в записи пути там, где вид значения ещё не разобран.
        if (key == u"-2") {
            pathText = std::u16string(root) + (document ? u"Number" : u"Code");
            return;
        }
        if (key == u"-3") {
            pathText = std::u16string(root) + (document ? u"Date" : u"Description");
            return;
        }
        if (document && (v8::base::equalsIgnoreCase(key, u"Code") ||
                         v8::base::equalsIgnoreCase(key, u"Код"))) {
            pathText = std::u16string(root) + u"Number";
            return;
        }
        if (document && (v8::base::equalsIgnoreCase(key, u"Description") ||
                         v8::base::equalsIgnoreCase(key, u"Наименование"))) {
            pathText = std::u16string(root) + u"Date";
            return;
        }
        if (const ObjectAttribute* attribute = findAttribute(info.attributes, key)) {
            pathText = std::u16string(root) + attribute->name;
            return;
        }
        if (const ObjectAttribute* section = findAttribute(info.tabularSections, key)) {
            pathText = std::u16string(root) + section->name;
            return;
        }
        // Колонка табличной части без UUID самой таблицы (двоичная запись
        // пишет `Объект.{0,guid колонки}`): имя дополняется именем таблицы,
        // если реквизит с таким UUID один — иначе путь остаётся прежним.
        const ObjectAttribute* section = nullptr;
        const ObjectAttribute* column = nullptr;
        for (const ObjectAttribute& table : info.tabularSections) {
            const ObjectAttribute* found = findAttribute(table.columns, key);
            if (found == nullptr) {
                continue;
            }
            if (column != nullptr) {
                return;
            }
            column = found;
            section = &table;
        }
        if (column != nullptr) {
            pathText = std::u16string(root) + section->name + u"." + column->name;
        }
        return;
    }
    // Два и три отрезка — табличная часть, её колонка и вложенный реквизит
    // ссылочного поля (`Объект.Услуги.Номенклатура.Code`).  Отрезок итога
    // колонки разбор формы помечает приставкой `@`: у него номер поля
    // `101000000`, а выгрузка пишет `Total<Имя колонки>` (ADR-0219).
    const bool total = segments[1].starts_with(kTotalSegmentMark);
    const std::u16string_view columnKey =
        total ? std::u16string_view(segments[1]).substr(kTotalSegmentMark.size())
              : segments[1];
    const ObjectAttribute* section = findAttribute(info.tabularSections, segments[0]);
    if (section == nullptr) {
        // Вложенный реквизит поля ссылочного типа: первый отрезок — GUID или
        // имя реквизита своего объекта (`Банк`), второй — реквизит объекта-цели
        // (`Город`).  Имя берётся из метаданных цели, а не из выгрузки: у
        // выгрузки путь уже именной, а записи формы чужой реквизит неизвестен.
        if (const ObjectAttribute* attribute = findAttribute(info.attributes, segments[0])) {
            applyNestedReferencePath(info, item, *attribute, segments[1], root);
        }
        return;
    }
    std::u16string columnName;
    if (const ObjectAttribute* column = findAttribute(section->columns, columnKey)) {
        columnName = column->name;
    } else if (columnKey == u"-2") {
        columnName = u"LineNumber";
    } else {
        columnName = std::u16string(columnKey);
    }
    std::u16string path = std::u16string(root) + section->name + u".";
    if (total) {
        path += u"Total";
    }
    path += columnName;
    if (segments.size() == 3) {
        // Вложенный реквизит ссылочной колонки: GUID принадлежит объекту, на
        // который она ссылается, и имя есть в его метаданных.  Имя элемента
        // формы (`nestedSegmentName`) — запасной путь для случая, когда
        // описания объекта-цели нет: оно склеено из имён, и у
        // «НоменклатураПартнера» + «Артикул» давало `НоменклатураАртикул`
        // вместо `Артикул` (ADR-0227).
        std::u16string nested;
        if (const ObjectAttribute* column = findAttribute(section->columns, columnKey)) {
            if (const ObjectReference* reference = findReference(info, column->typeName)) {
                if (const ObjectAttribute* attribute =
                        findAttribute(reference->attributes, segments[2])) {
                    nested = attribute->name;
                }
            }
        }
        if (nested.empty()) {
            nested = nestedSegmentName(item->name, columnName, segments[2]);
        }
        path += u"." + nested;
    }
    pathText = std::move(path);
}

/// Поле, привязанное к текущей строке таблицы: выгрузка пишет
/// `Items.<таблица>.CurrentData.<поле>`, двоичная запись — GUID колонки
/// (`{2,{номер элемента,GUID коллекции},{0,guid}}`).  Имя колонки берётся из
/// описания объекта; у таблицы-реквизита формы его подставляет разбор формы.
/// Подписи и вида значения здесь не добавляется: у выгрузки такой путь их
/// тоже не даёт (ADR-0219).
void applyCurrentDataPathNames(const ObjectInfo& info, Item* item) {
    constexpr std::u16string_view marker = u".CurrentData.";
    const std::size_t found = item->dataPath.rfind(marker);
    if (found == std::u16string::npos) {
        return;
    }
    const std::u16string_view field =
        std::u16string_view(item->dataPath).substr(found + marker.size());
    if (field.empty() || field.find(u'.') != std::u16string_view::npos) {
        return;
    }
    if (const ObjectAttribute* attribute = findAttribute(info.attributes, field)) {
        item->dataPath =
            item->dataPath.substr(0, found + marker.size()) + attribute->name;
        return;
    }
    for (const ObjectAttribute& table : info.tabularSections) {
        const ObjectAttribute* column = findAttribute(table.columns, field);
        if (column == nullptr || column->name.empty()) {
            continue;
        }
        item->dataPath =
            item->dataPath.substr(0, found + marker.size()) + column->name;
        return;
    }
}

void applyItem(const ObjectInfo& info, Item* item, std::u16string_view listRoot) {
    applyListColumn(info, item, listRoot);
    applyCurrentDataPathNames(info, item);
    const std::u16string path = item->dataPath;
    if (!path.empty()) {
        const std::size_t firstDot = path.find(u'.');
        const std::u16string root = firstDot == std::u16string::npos
                                        ? path
                                        : path.substr(0, firstDot);
        const std::u16string main = mainAttributeName(info.kind);
        // Главный реквизит формы: `Объект` у документа, справочника и
        // обработки, `Отчет` у отчёта (ADR-0228).  Оба корня равноправны:
        // двоичная запись собирает пути от `Объект.` и переименовывает корень
        // после разбора, а выгрузка пишет имя главного реквизита из
        // метаданных.
        if (v8::base::equalsIgnoreCase(root, u"Объект") ||
            v8::base::equalsIgnoreCase(root, main)) {
            const std::u16string prefix = root + u".";
            const std::u16string rest = firstDot == std::u16string::npos
                                            ? std::u16string()
                                            : path.substr(firstDot + 1);
            const std::size_t secondDot = rest.find(u'.');
            const std::u16string section =
                secondDot == std::u16string::npos ? rest : rest.substr(0, secondDot);
            const std::u16string column =
                secondDot == std::u16string::npos ? std::u16string()
                                                  : rest.substr(secondDot + 1);
            const ObjectAttribute* attribute = nullptr;
            // Первый отрезок — табличная часть своего объекта: у поля внутри
            // таблицы путь `Объект.<ТЧ>.<колонка>`.  У реквизита ссылочного
            // типа тот же вид пути (`Объект.Банк.Город`), но второй отрезок —
            // реквизит чужого объекта, и стандартные коды табличной части к
            // нему не относятся: `Объект.Банк.-2` — это код банка, а не номер
            // строки (ADR-0227).
            const ObjectAttribute* sectionAttribute =
                column.empty() ? nullptr : findAttribute(info.tabularSections, section);
            if (!section.empty() && column.empty()) {
                attribute = findAttribute(info.attributes, section);
                if (attribute == nullptr) {
                    // Поле колонки табличной части в двоичной форме может
                    // прийти одним UUID, без UUID самой таблицы.  Подпись всё
                    // равно берётся из описания колонки.
                    for (const ObjectAttribute& table : info.tabularSections) {
                        attribute = findAttribute(table.columns, section);
                        if (attribute != nullptr) {
                            break;
                        }
                    }
                }
            } else if (sectionAttribute != nullptr) {
                attribute = findAttribute(sectionAttribute->columns, column);
            }
            if (attribute != nullptr) {
                applyToItem(*attribute, item);
            } else if (sectionAttribute != nullptr &&
                       v8::base::equalsIgnoreCase(column, u"LineNumber")) {
                // Стандартная колонка номера строки табличной части: в
                // описании объекта её нет, а платформа подписывает колонку
                // «Номер строки».  Путь выгрузки `Объект.<ТЧ>.LineNumber`
                // приходит сразу именем, поэтому правило нужно обоим разборам:
                // у базы подпись ставилась по коду `-2`, а выгрузка оставалась
                // с именем элемента (`ТоварыНомерСтроки`, ADR-0222).
                item->standardColumn = -2;
                if (item->synonym.empty()) {
                    item->synonym = u"Номер строки";
                }
            } else if (sectionAttribute != nullptr && !column.empty() &&
                       column.starts_with(u'-')) {
                // Стандартный реквизит табличной части: в описании объекта
                // его нет, но 1С подписывает колонку его синонимом.  Метрика
                // по форме «АвансовыйОтчет» УТ 11.5: путь `{3,{1},{0,guid ТЧ},
                // {-2}}` — колонка номера строки, заголовок «Номер строки».
                if (column == u"-2") {
                    item->standardColumn = -2;
                    if (item->synonym.empty()) {
                        item->synonym = u"Номер строки";
                    }
                }
            } else if (column.empty()) {
                // «Объект.Дата» и «Объект.Номер» — стандартные реквизиты
                // документа; в списке реквизитов их нет, но платформа рисует
                // дату календарём, а номер строкой.
                const std::u16string name = lastSegment(section);
                const bool document = v8::base::equalsIgnoreCase(info.kind, u"Document") ||
                                      v8::base::equalsIgnoreCase(info.kind, u"Документ");
                if (v8::base::equalsIgnoreCase(name, u"Date") ||
                    v8::base::equalsIgnoreCase(name, u"Дата")) {
                    item->valueKind = ValueKind::Date;
                } else if (document &&
                           v8::base::equalsIgnoreCase(name, u"Description")) {
                    // Двоичный путь -3 у документа — это дата, а не
                    // «Наименование»: имя стандартного реквизита зависит от
                    // вида объекта, а разбор пути вида объекта не знает.
                    item->valueKind = ValueKind::Date;
                } else if (v8::base::equalsIgnoreCase(name, u"Number") ||
                           v8::base::equalsIgnoreCase(name, u"Номер")) {
                    // Стандартный номер документа платформа подписывает
                    // «Номер».  Двоичный путь приходит кодом `-2` (как «Код» у
                    // справочника), и синоним ставился там; у выгрузки путь
                    // сразу `Объект.Number`, поэтому правило переезжает сюда —
                    // иначе синоним был только у одного разбора (ADR-0222).
                    if (document && item->synonym.empty()) {
                        item->synonym = u"Номер";
                    }
                    item->valueKind = ValueKind::String;
                } else if (document &&
                           (v8::base::equalsIgnoreCase(name, u"Code") ||
                            v8::base::equalsIgnoreCase(name, u"Код"))) {
                    // Внутренний код «-2» у документа — это номер, а не код:
                    // 1С подписывает его «Номер», хотя двоичный DataPath
                    // записан как у справочника («Code»).
                    if (item->synonym.empty()) {
                        item->synonym = u"Номер";
                    }
                    item->valueKind = ValueKind::String;
                }
            }
            applyObjectPathNames(info, item, prefix);
        }
    }
    // Путь заголовка (`<TitleDataPath>`): двоичная запись адресует те же
    // реквизиты и табличные части, что и DataPath, — `Объект.<guid ТЧ>.RowsCount`
    // против `Объект.<ТЧ>.RowsCount` в выгрузке (заголовки страниц «Расходы»,
    // «Оплата поставщикам», «Конвертация валюты» авансового отчёта, ADR-0233).
    if (!item->titleDataPath.empty()) {
        const std::size_t firstDot = item->titleDataPath.find(u'.');
        if (firstDot != std::u16string::npos) {
            const std::u16string root = item->titleDataPath.substr(0, firstDot);
            const std::u16string main = mainAttributeName(info.kind);
            if (v8::base::equalsIgnoreCase(root, u"Объект") ||
                v8::base::equalsIgnoreCase(root, main)) {
                applyObjectPathNames(info, item, root + u".", &item->titleDataPath);
            }
        }
    }
}

/// Обход формы с контекстом таблицы: колонки динамического списка получают
/// синонимы, только пока обход идёт по такой таблице (`listRoot` — её DataPath).
/// Контекст наследуется вложенными группами: колонки лежат и в группах колонок.
void applyInForm(const ObjectInfo& info, const Form& form, Item* item,
                 std::u16string_view listRoot) {
    applyItem(info, item, listRoot);
    std::u16string_view childRoot = listRoot;
    if (item->type == ItemType::Table) {
        childRoot = isDynamicListTable(form, *item) ? std::u16string_view(item->dataPath)
                                                    : std::u16string_view();
    }
    for (Item& child : item->children) {
        applyInForm(info, form, &child, childRoot);
    }
}

} // namespace

ValueKind valueKindFromTypeName(std::u16string_view typeName, int stringLength) {
    if (typeName.empty()) {
        return ValueKind::Unknown;
    }
    if (typeName == u"xs:string") {
        return stringLength == 0 ? ValueKind::UnlimitedString : ValueKind::String;
    }
    if (typeName == u"xs:dateTime" || typeName == u"xs:date") {
        return ValueKind::Date;
    }
    if (typeName == u"xs:boolean") {
        return ValueKind::Boolean;
    }
    if (typeName == u"xs:decimal" || typeName == u"xs:double" || typeName == u"xs:int" ||
        typeName == u"xs:long") {
        return ValueKind::Number;
    }
    if (typeName.find(u"EnumRef.") != std::u16string_view::npos ||
        typeName.find(u"ПеречислениеСсылка.") != std::u16string_view::npos) {
        return ValueKind::Enum;
    }
    // Русские имена видов приходят из `Reader::typeNameForGuid`: там типы
    // названы так, как их пишет Конфигуратор, а не схемой выгрузки.
    if (typeName.find(u"Ref.") != std::u16string_view::npos ||
        typeName.find(u"Ссылка.") != std::u16string_view::npos) {
        return ValueKind::Reference;
    }
    // `cfg:Characteristic.СтатьиРасходов` — ссылка на план видов характеристик:
    // в выгрузке этот вид ссылки назван коротким `Characteristic`, а не
    // `ChartOfCharacteristicTypesRef` (в описаниях объектов УТ 11.5.22 таких
    // записей 252 против 261).  Без правила «Аналитика расходов/активов» акта
    // премии клиенту оставалась полем неизвестного вида и получала 210 px
    // вместо 280, как у ссылки (ADR-0234).
    if (typeName.find(u"Characteristic.") != std::u16string_view::npos) {
        return ValueKind::Reference;
    }
    // `cfg:DefinedType.ДенежнаяСумма` — составной тип, но денежные суммы 1С
    // всегда показывает числом: пустая сумма — «0», отклонённая — красным.
    const bool definedType = typeName.find(u"DefinedType.") != std::u16string_view::npos ||
                             typeName.find(u"ОпределяемыйТип.") != std::u16string_view::npos;
    if (definedType &&
        (typeName.find(u"Сумма") != std::u16string_view::npos ||
         typeName.find(u"Денеж") != std::u16string_view::npos ||
         typeName.find(u"Деньг") != std::u16string_view::npos)) {
        return ValueKind::Number;
    }
    // Остальные определяемые типы платформа раскрывает по фактическому
    // значению; вид поля остаётся неизвестным.
    return ValueKind::Unknown;
}

bool parseObjectInfoXml(std::u16string_view xmlText, ObjectInfo* info,
                        std::u16string* error) {
    if (info == nullptr) {
        if (error != nullptr) {
            *error = u"Не передан результат разбора метаданных";
        }
        return false;
    }
    *info = ObjectInfo{};
    const std::optional<xml::XmlDocument> document = xml::XmlDocument::parse(xmlText);
    if (!document.has_value()) {
        if (error != nullptr) {
            *error = u"XML метаданных не разобран";
        }
        return false;
    }
    const Node* root = document->documentElement();
    if (root == nullptr || root->localName() != u"MetaDataObject") {
        if (error != nullptr) {
            *error = u"Корневой элемент не MetaDataObject";
        }
        return false;
    }
    const Node* object = nullptr;
    for (const std::unique_ptr<Node>& child : root->children()) {
        if (child->kind() == xml::NodeKind::Element) {
            // Document, Catalog, DataProcessor, CommonForm…
            object = child.get();
            break;
        }
    }
    if (object == nullptr) {
        if (error != nullptr) {
            *error = u"В MetaDataObject нет описания объекта";
        }
        return false;
    }
    info->kind = object->localName();
    const Node* properties = elementChild(object, u"Properties");
    info->name = elementText(properties, u"Name");
    info->synonym = localized(elementChild(properties, u"Synonym"));

    if (const Node* children = elementChild(object, u"ChildObjects")) {
        for (const std::unique_ptr<Node>& child : children->children()) {
            if (child->kind() != xml::NodeKind::Element) {
                continue;
            }
            if (child->localName() == u"Attribute") {
                info->attributes.push_back(parseAttribute(child.get()));
            } else if (child->localName() == u"TabularSection") {
                info->tabularSections.push_back(parseAttribute(child.get()));
            }
        }
    }
    return true;
}

void applyObjectInfo(const ObjectInfo& info, Form* form) {
    if (form == nullptr) {
        return;
    }
    if (form->object.name == info.name && !info.name.empty()) {
        return;
    }
    form->object = info;
    for (Item& item : form->items) {
        applyInForm(info, *form, &item, std::u16string_view());
    }
}

} // namespace v8::form
