/// Макеты объектов (`Справочник.Макет`, `Документ.Макет`, `Отчёт.Макет`,
/// `Обработка.Макет`, макеты планов обмена/счетов/видов характеристик).
///
/// Замер 8.3.27 (документ `Заказ` с двумя макетами, загруженными XML-выгрузкой
/// через `/LoadConfigFromFiles` + `/UpdateDBCfg`; затем `1cd config
/// --extract`):
///
/// - описатель макета — отдельный файл `<uuid>`, форма
///   `{1,{2,<тип>,\n{3,\n{1,0,<uuid>},"<имя>",<синоним>,"<комментарий>",0,0,
///   <нулевой UUID>,0}\n},0}`; тип — число платформы (`0` табличный документ,
///   `4` текстовый), у общего макета (`common_template.inc`) тот же номер стоит
///   третьим, а у макета объекта — вторым элементом `{2,<тип>,…}`;
/// - у макета справочника раскладка та же: замер на УТ 11.5.22
///   (`Справочник.Номенклатура`, три макета) — описатель
///   `{1,{2,0,{3,{1,0,<uuid>},"ПФ_MXL_КарточкаНоменклатуры",{1,"ru","…"},"",
///   0,0,<нулевой UUID>,0}},0}` совпадает с документным поле в поле;
/// - UUID макета лежит в коллекции `Templates`
///   (`3daea016-69b7-4ed4-9453-127911372fe6`) описателя владельца:
///   `{3daea016-…,<число>,<uuid>…}`; в списке класса корня конфигурации макетов
///   нет — макет объекта существует только внутри своего владельца;
/// - тело — отдельный файл `<uuid>.0`: табличный документ байтами MXL,
///   текстовый документ байтами файла, схема компоновки — байтами схемы;
///   двоичные данные — текст `{1,{#base64:…}}` (та же раскладка, что у общего
///   макета, ADR-0109).

namespace {

/// Коллекция макетов в описателе объекта (`SectionKind::Templates` у читателя).
constexpr char16_t kTemplatesCollection[] = u"3daea016-69b7-4ed4-9453-127911372fe6";

/// Вид, у которого движок пишет макеты: идентификатор, имя и GUID коллекции в
/// корне конфигурации.
struct TemplateOwnerKindEntry {
    const char16_t* id;
    const char16_t* title;
    const char16_t* collectionUuid;
};

constexpr TemplateOwnerKindEntry kTemplateOwnerKindEntries[] = {
    {u"Catalog", u"Справочник", u"cf4abea6-37b2-11d4-940f-008048da11f9"},
    {u"Document", u"Документ", u"061d872a-5787-460e-95ac-ed74ea3a3e84"},
    {u"Report", u"Отчет", u"631b75a0-29e2-11d6-a3c7-0050bae0a776"},
    {u"DataProcessor", u"Обработка", u"bf845118-327b-4682-b5c6-285d2a0eb296"},
    // Планы: коллекция `Templates` есть в их описателях на том же месте, что у
    // документа (замерено по шаблонам планов в config_writer.cpp), поэтому
    // макеты пишутся тем же движком.
    {u"ExchangePlan", u"План обмена", u"857c4a91-e5f4-4fac-86ec-787626f1c108"},
    {u"ChartOfAccounts", u"План счетов", u"238e7e88-3c5f-48b2-8a3b-81ebbecb20ed"},
    {u"ChartOfCharacteristicTypes", u"План видов характеристик",
     u"82a1b659-b220-4d94-a9bd-14d757b95a48"},
};

/// Тип макета: имя платформы, число описателя и подпись (ADR-0109).
struct TemplateTypeEntry {
    const char16_t* name;
    const char16_t* number;
    const char16_t* title;
};

constexpr TemplateTypeEntry kTemplateTypeEntries[] = {
    {u"SpreadsheetDocument", u"0", u"Табличный документ"},
    {u"BinaryData", u"1", u"Двоичные данные"},
    {u"ActiveDocument", u"2", u"Активный документ"},
    {u"HTMLDocument", u"3", u"HTML-документ"},
    {u"TextDocument", u"4", u"Текстовый документ"},
    {u"GraphicalSchema", u"5", u"Графическая схема"},
    {u"DataCompositionSchema", u"6", u"Схема компоновки данных"},
};

/// «Отчёт» и «Отчет» — одно и то же название вида: платформа пишет `Отчет`, а
/// люди и часть выгрузок — через `ё`.
std::u16string foldTemplateKindName(std::u16string_view text) {
    std::u16string folded = v8::base::foldCase(v8::base::trim(text));
    for (char16_t& ch : folded) {
        if (ch == u'ё') {
            ch = u'е';
        }
    }
    return folded;
}

bool templateKindMatches(std::u16string_view idOrTitle, const TemplateOwnerKindEntry& entry) {
    const std::u16string query = foldTemplateKindName(idOrTitle);
    return query == foldTemplateKindName(entry.id) || query == foldTemplateKindName(entry.title);
}

const TemplateOwnerKindEntry* findTemplateOwnerKind(std::u16string_view idOrTitle) {
    for (const TemplateOwnerKindEntry& entry : kTemplateOwnerKindEntries) {
        if (templateKindMatches(idOrTitle, entry)) {
            return &entry;
        }
    }
    return nullptr;
}

std::u16string templateOwnerKindsMessage() {
    std::u16string message = u"Макеты пишутся только у видов:";
    for (const TemplateOwnerKindEntry& entry : kTemplateOwnerKindEntries) {
        message += u" ";
        message += entry.id;
        message += u" («";
        message += entry.title;
        message += u"»)";
    }
    return message;
}

bool templateTypeNumberFromName(std::u16string_view name, std::u16string* number) {
    const std::u16string query = v8::base::trim(name);
    if (query.empty()) {
        *number = u"0";
        return true;
    }
    for (const TemplateTypeEntry& entry : kTemplateTypeEntries) {
        if (v8::base::equalsIgnoreCase(query, entry.name) ||
            v8::base::equalsIgnoreCase(query, entry.title) || query == entry.number) {
            *number = entry.number;
            return true;
        }
    }
    return false;
}

std::u16string templateTypeName(std::u16string_view number) {
    for (const TemplateTypeEntry& entry : kTemplateTypeEntries) {
        if (number == entry.number) {
            return entry.name;
        }
    }
    return u"SpreadsheetDocument";
}

/// Номер типа из описателя макета.  У макета объекта он стоит вторым элементом
/// `{1,{2,<тип>,…}`; у общего макета номер третий и читается другим кодом.
bool templateTypeNumberFromDescriptor(std::u16string_view text, std::u16string* number) {
    std::size_t i = 0;
    skipSpace(text, i);
    if (i >= text.size() || text[i] != u'{') {
        return false;
    }
    ++i;
    skipSpace(text, i);
    const std::optional<std::uint64_t> version = readNumber(text, i);
    if (!version.has_value()) {
        return false;
    }
    skipSpace(text, i);
    if (i >= text.size() || text[i] != u',') {
        return false;
    }
    ++i;
    skipSpace(text, i);
    if (i >= text.size() || text[i] != u'{') {
        return false;
    }
    ++i;
    skipSpace(text, i);
    // Первый элемент вложенного списка — метка формы записи макета объекта
    // (у замера `2`), второй — тип макета.
    const std::optional<std::uint64_t> marker = readNumber(text, i);
    if (!marker.has_value()) {
        return false;
    }
    skipSpace(text, i);
    if (i >= text.size() || text[i] != u',') {
        return false;
    }
    ++i;
    skipSpace(text, i);
    const std::optional<std::uint64_t> type = readNumber(text, i);
    if (!type.has_value()) {
        return false;
    }
    *number = numberText(*type);
    return true;
}

/// `{<uuid>,"<имя>",<синоним>,"<комментарий>",…}` — общий блок полей макета.
/// Тот же, что у объектов: имя, локализованный синоним и комментарий.
std::u16string renderTemplateDescriptor(const std::u16string& uuid,
                                        const std::u16string& typeNumber,
                                        const std::u16string& name, const std::u16string& synonym,
                                        const std::u16string& comment) {
    std::u16string text = u"{1,\n{2,";
    text += typeNumber;
    text += u",\n{3,\n{1,0,";
    text += uuid;
    text += u"},";
    text += quoteString(name);
    text += u",\n";
    text += localizedList(synonym);
    text += u",";
    text += quoteString(comment);
    text += u",0,0,00000000-0000-0000-0000-000000000000,0}\n},0}";
    return text;
}

/// UUID макетов из коллекции `Templates` описателя владельца.
std::vector<std::u16string> templateUuidsFromOwner(std::u16string_view text) {
    const std::u16string marker = u"{" + std::u16string(kTemplatesCollection);
    const std::size_t markerPos = text.find(marker);
    if (markerPos == std::u16string_view::npos) {
        return {};
    }
    std::size_t i = markerPos + marker.size();
    if (i >= text.size() || text[i] != u',') {
        return {};
    }
    ++i;
    const std::size_t countStart = i;
    while (i < text.size() && text[i] >= u'0' && text[i] <= u'9') {
        ++i;
    }
    if (i == countStart) {
        return {};
    }
    const std::uint64_t count = static_cast<std::uint64_t>(
        std::stoull(v8::base::toUtf8(text.substr(countStart, i - countStart))));
    const std::size_t end = text.find(u'}', i);
    if (end == std::u16string_view::npos || (i != end && text[i] != u',')) {
        return {};
    }
    std::vector<std::u16string> result;
    while (i < end) {
        if (text[i] == u',' || text[i] == u'\r' || text[i] == u'\n' || text[i] == u' ') {
            ++i;
            continue;
        }
        const std::size_t start = i;
        while (i < end && text[i] != u',' && text[i] != u'\r' && text[i] != u'\n') {
            ++i;
        }
        std::u16string item(text.substr(start, i - start));
        while (!item.empty() && item.back() == u' ') {
            item.pop_back();
        }
        if (!item.empty()) {
            result.push_back(std::move(item));
        }
    }
    if (result.size() != count) {
        return {};
    }
    return result;
}

/// Добавляет UUID макета в коллекцию описателя владельца: счётчик растёт на
/// единицу, UUID встаёт последним элементом списка.
std::optional<std::u16string>
appendTemplateUuid(std::u16string_view text, const std::u16string& uuid, std::u16string* error) {
    const std::u16string marker = u"{" + std::u16string(kTemplatesCollection);
    const std::size_t markerPos = text.find(marker);
    if (markerPos == std::u16string_view::npos) {
        setError(error, u"В описателе объекта нет коллекции макетов");
        return std::nullopt;
    }
    std::size_t i = markerPos + marker.size();
    if (i >= text.size() || text[i] != u',') {
        setError(error, u"Коллекция макетов объекта имеет неизвестный формат");
        return std::nullopt;
    }
    ++i;
    const std::size_t countStart = i;
    while (i < text.size() && text[i] >= u'0' && text[i] <= u'9') {
        ++i;
    }
    if (i == countStart) {
        setError(error, u"В коллекции макетов объекта нет счётчика");
        return std::nullopt;
    }
    const std::uint64_t count = static_cast<std::uint64_t>(
        std::stoull(v8::base::toUtf8(text.substr(countStart, i - countStart))));
    const std::size_t listEnd = text.find(u'}', i);
    if (listEnd == std::u16string_view::npos) {
        setError(error, u"Коллекция макетов объекта не закрыта");
        return std::nullopt;
    }
    // Формат проверяется до записи: `{guid,<счётчик>,<uuid>…}` — после счётчика
    // либо конец списка (пустая коллекция), либо запятая.  Иначе коллекция
    // собрана не ядром, и вставка превратила бы её в мусор.
    if (i != listEnd && text[i] != u',') {
        setError(error, u"Коллекция макетов объекта имеет неизвестный формат");
        return std::nullopt;
    }
    std::size_t items = 0;
    for (std::size_t pos = i; pos < listEnd;) {
        if (text[pos] == u',' || text[pos] == u'\r' || text[pos] == u'\n' || text[pos] == u' ') {
            ++pos;
            continue;
        }
        const std::size_t start = pos;
        while (pos < listEnd && text[pos] != u',' && text[pos] != u'\r' && text[pos] != u'\n') {
            ++pos;
        }
        if (pos > start) {
            ++items;
        }
    }
    if (items != count) {
        setError(error, u"Число макетов в коллекции не совпадает со счётчиком");
        return std::nullopt;
    }
    std::u16string result(text);
    result.replace(countStart, i - countStart, numberText(count + 1));
    const std::size_t insertAt = result.find(u'}', countStart);
    if (insertAt == std::u16string::npos) {
        setError(error, u"Коллекция макетов объекта не закрыта");
        return std::nullopt;
    }
    // После замены счётчика запятая перед закрывающей скобкой нужна всегда:
    // пустая коллекция `{guid,0}` тоже становится `{guid,1,<uuid>}`.
    result.insert(insertAt, u"," + uuid);
    return result;
}

/// Убирает UUID макета из коллекции описателя владельца: счётчик уменьшается на
/// единицу, элемент исчезает, остальные остаются в прежнем порядке.  Пустая
/// коллекция пишется ровно как `{guid,0}` — так её оставляет платформа
/// (замер ADR-0172).  Формат проверяется до записи: собранную не ядром
/// коллекцию правка превратила бы в мусор.
std::optional<std::u16string> removeTemplateUuid(std::u16string_view text,
                                                 const std::u16string& uuid,
                                                 std::u16string* error) {
    const std::u16string marker = u"{" + std::u16string(kTemplatesCollection);
    const std::size_t markerPos = text.find(marker);
    if (markerPos == std::u16string_view::npos) {
        setError(error, u"В описателе объекта нет коллекции макетов");
        return std::nullopt;
    }
    std::size_t i = markerPos + marker.size();
    if (i >= text.size() || text[i] != u',') {
        setError(error, u"Коллекция макетов объекта имеет неизвестный формат");
        return std::nullopt;
    }
    ++i;
    const std::size_t countStart = i;
    while (i < text.size() && text[i] >= u'0' && text[i] <= u'9') {
        ++i;
    }
    if (i == countStart) {
        setError(error, u"В коллекции макетов объекта нет счётчика");
        return std::nullopt;
    }
    const std::uint64_t count = static_cast<std::uint64_t>(
        std::stoull(v8::base::toUtf8(text.substr(countStart, i - countStart))));
    const std::size_t listEnd = text.find(u'}', i);
    if (listEnd == std::u16string_view::npos) {
        setError(error, u"Коллекция макетов объекта не закрыта");
        return std::nullopt;
    }
    if (i != listEnd && text[i] != u',') {
        setError(error, u"Коллекция макетов объекта имеет неизвестный формат");
        return std::nullopt;
    }
    std::vector<std::u16string> entries;
    for (std::size_t pos = i; pos < listEnd;) {
        if (text[pos] == u',' || text[pos] == u'\r' || text[pos] == u'\n' || text[pos] == u' ') {
            ++pos;
            continue;
        }
        const std::size_t start = pos;
        while (pos < listEnd && text[pos] != u',' && text[pos] != u'\r' && text[pos] != u'\n') {
            ++pos;
        }
        std::u16string entry(text.substr(start, pos - start));
        while (!entry.empty() && entry.back() == u' ') {
            entry.pop_back();
        }
        if (!entry.empty()) {
            entries.push_back(std::move(entry));
        }
    }
    if (entries.size() != count) {
        setError(error, u"Число макетов в коллекции не совпадает со счётчиком");
        return std::nullopt;
    }
    std::u16string list = u"{" + std::u16string(kTemplatesCollection) + u",";
    std::uint64_t kept = 0;
    std::u16string tail;
    bool removed = false;
    for (const std::u16string& entry : entries) {
        if (v8::base::equalsIgnoreCase(entry, uuid)) {
            removed = true;
            continue;
        }
        tail += u",";
        tail += entry;
        ++kept;
    }
    if (!removed) {
        setError(error, u"Макет «" + uuid + u"» не найден в коллекции макетов объекта");
        return std::nullopt;
    }
    list += numberText(kept);
    list += tail;
    list += u"}";
    std::u16string result(text);
    result.replace(markerPos, listEnd - markerPos + 1, list);
    return result;
}

/// Владелец по виду и имени: UUID, текст описателя и его поля.
bool findTemplateOwner(const std::vector<FileRow>& rows, std::u16string_view configText,
                       const TemplateOwnerKindEntry& kind, std::u16string_view ownerName,
                       std::u16string* uuid, std::u16string* text, ObjectHeader* header,
                       std::u16string* error) {
    std::u16string listError;
    const std::vector<std::u16string> uuids =
        classListUuids(configText, kind.collectionUuid, &listError);
    if (!listError.empty()) {
        setError(error, listError);
        return false;
    }
    const std::u16string wanted = v8::base::trim(ownerName);
    if (wanted.empty()) {
        setError(error, u"Не указано имя объекта");
        return false;
    }
    for (const std::u16string& candidate : uuids) {
        const FileRow* row = findFile(rows, candidate);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> decoded = decodePayload(row->stored, nullptr);
        if (!decoded.has_value()) {
            continue;
        }
        ObjectHeader candidateHeader;
        if (!locateObjectHeader(*decoded, candidate, &candidateHeader, nullptr)) {
            continue;
        }
        if (!v8::base::equalsIgnoreCase(candidateHeader.name, wanted) && candidate != wanted) {
            continue;
        }
        if (uuid != nullptr) {
            *uuid = candidate;
        }
        if (header != nullptr) {
            *header = std::move(candidateHeader);
        }
        if (text != nullptr) {
            *text = *decoded;
        }
        return true;
    }
    setError(error,
             u"«" + std::u16string(kind.title) + u" «" + wanted + u"» не найден в конфигурации");
    return false;
}

/// UUID макета по имени (или по UUID) среди коллекции владельца.  Имя лежит в
/// описателе макета, поэтому описатели читаются, когда UUID не совпал.
bool findTemplateUuid(const std::vector<FileRow>& rows, std::u16string_view ownerText,
                      std::u16string_view templateName, std::u16string* uuid,
                      std::u16string* error) {
    const std::vector<std::u16string> uuids = templateUuidsFromOwner(ownerText);
    if (uuids.empty()) {
        setError(error, u"У объекта нет макетов");
        return false;
    }
    const std::u16string wanted = v8::base::trim(templateName);
    if (wanted.empty()) {
        setError(error, u"Не указано имя макета");
        return false;
    }
    for (const std::u16string& candidate : uuids) {
        if (candidate == wanted) {
            *uuid = candidate;
            return true;
        }
    }
    for (const std::u16string& candidate : uuids) {
        const FileRow* row = findFile(rows, candidate);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> decoded = decodePayload(row->stored, nullptr);
        if (!decoded.has_value()) {
            continue;
        }
        ObjectHeader header;
        if (locateObjectHeader(*decoded, candidate, &header, nullptr) &&
            v8::base::equalsIgnoreCase(header.name, wanted)) {
            *uuid = candidate;
            return true;
        }
    }
    setError(error, u"Макет «" + wanted + u"» не найден у объекта");
    return false;
}

} // namespace

bool isTemplateOwnerKind(std::u16string_view kindOrTitle) {
    return findTemplateOwnerKind(kindOrTitle) != nullptr;
}

bool listObjectTemplates(const std::filesystem::path& databasePath, std::u16string_view ownerKind,
                         std::u16string_view ownerName, std::vector<ObjectTemplateInfo>* templates,
                         std::u16string* error) {
    if (templates == nullptr) {
        setError(error, u"Не передан приёмник списка макетов");
        return false;
    }
    templates->clear();
    const TemplateOwnerKindEntry* kind = findTemplateOwnerKind(ownerKind);
    if (kind == nullptr) {
        setError(error, templateOwnerKindsMessage());
        return false;
    }
    const std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    std::vector<FileRow> rows;
    if (currentFileTable(*database, &rows, error) == nullptr) {
        return false;
    }
    std::u16string configText;
    if (!loadConfigRowText(rows, &configText, nullptr, error)) {
        return false;
    }
    std::u16string ownerUuid;
    std::u16string ownerText;
    if (!findTemplateOwner(rows, configText, *kind, ownerName, &ownerUuid, &ownerText, nullptr,
                           error)) {
        return false;
    }
    for (const std::u16string& uuid : templateUuidsFromOwner(ownerText)) {
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> decoded = decodePayload(row->stored, error);
        if (!decoded.has_value()) {
            return false;
        }
        ObjectHeader header;
        if (!locateObjectHeader(*decoded, uuid, &header, nullptr)) {
            continue;
        }
        ObjectTemplateInfo info;
        info.uuid = uuid;
        info.name = header.name;
        info.synonym = header.synonym;
        info.comment = header.comment;
        std::u16string typeNumber = u"0";
        templateTypeNumberFromDescriptor(*decoded, &typeNumber);
        info.type = templateTypeName(typeNumber);
        templates->push_back(std::move(info));
    }
    return true;
}

bool addObjectTemplate(DatabaseEditor& editor, const ObjectTemplateDraft& draft,
                       ObjectResult* result, std::u16string* error) {
    const TemplateOwnerKindEntry* kind = findTemplateOwnerKind(draft.owner.kind);
    if (kind == nullptr) {
        setError(error, templateOwnerKindsMessage());
        return false;
    }
    const std::u16string name = v8::base::trim(draft.name);
    if (!isValidObjectName(name)) {
        setError(error, invalidNameMessage(name));
        return false;
    }
    std::u16string typeNumber;
    if (!templateTypeNumberFromName(draft.type, &typeNumber)) {
        setError(error, u"Неизвестный тип макета: «" + v8::base::trim(draft.type) +
                            u"». Доступны: SpreadsheetDocument, BinaryData, ActiveDocument, "
                            u"HTMLDocument, TextDocument, GraphicalSchema, DataCompositionSchema");
        return false;
    }

    std::vector<FileRow> rows;
    std::u16string configText;
    bool configurationCreated = false;
    std::size_t cachesReset = 0;
    if (!loadWorkingConfiguration(editor, &rows, &configText, nullptr, &configurationCreated,
                                  &cachesReset, error)) {
        return false;
    }
    std::u16string ownerUuid;
    std::u16string ownerText;
    if (!findTemplateOwner(rows, configText, *kind, draft.owner.name, &ownerUuid, &ownerText,
                           nullptr, error)) {
        return false;
    }
    const std::vector<std::u16string> existing = templateUuidsFromOwner(ownerText);
    for (const std::u16string& candidate : existing) {
        const FileRow* row = findFile(rows, candidate);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> decoded = decodePayload(row->stored, nullptr);
        if (!decoded.has_value()) {
            continue;
        }
        ObjectHeader header;
        if (locateObjectHeader(*decoded, candidate, &header, nullptr) &&
            v8::base::equalsIgnoreCase(header.name, name)) {
            setError(error, u"Макет «" + name + u"» уже есть у объекта «" +
                                v8::base::trim(draft.owner.name) + u"»");
            return false;
        }
    }

    std::u16string uuid = v8::base::trim(draft.uuid);
    if (uuid.empty()) {
        uuid = v8::base::Guid::generate().toString();
    } else if (!isBareGuidName(uuid)) {
        setError(error, u"Некорректный UUID макета: «" + uuid + u"»");
        return false;
    }
    const std::u16string descriptor = renderTemplateDescriptor(
        uuid, typeNumber, name, v8::base::trim(draft.synonym), v8::base::trim(draft.comment));
    const std::optional<std::u16string> updatedOwner = appendTemplateUuid(ownerText, uuid, error);
    if (!updatedOwner.has_value()) {
        return false;
    }
    const FileRow* ownerRow = findFile(rows, ownerUuid);
    if (ownerRow == nullptr) {
        setError(error, u"В конфигурации нет описателя объекта «" +
                            v8::base::trim(draft.owner.name) + u"»");
        return false;
    }
    const FileRow* versionsRow = nullptr;
    std::u16string versionsText;
    if (!readVersionsRow(rows, &versionsRow, &versionsText, error)) {
        return false;
    }
    std::optional<std::u16string> updatedVersions = upsertVersion(versionsText, uuid, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    updatedVersions = upsertVersion(*updatedVersions, ownerUuid, error);
    if (!updatedVersions.has_value()) {
        return false;
    }

    const std::vector<std::uint8_t> descriptorPayload = encodePayload(descriptor);
    if (!appendFileRow(editor, kConfigTable, uuid, u"0", numberText(descriptorPayload.size()), u"0",
                       v8::storage::deflateStored(descriptorPayload), error)) {
        return false;
    }
    const std::vector<std::uint8_t> ownerPayload = encodePayload(*updatedOwner);
    if (!replaceFileRow(editor, kConfigTable, *ownerRow, v8::storage::deflateStored(ownerPayload),
                        ownerPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(),
                        error)) {
        return false;
    }
    std::size_t removedCaches = cachesReset;
    if (!resetStructuralCaches(editor, &removedCaches, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = uuid;
        result->name = name;
        result->configurationCreated = configurationCreated;
        result->cachesReset = removedCaches;
    }
    return true;
}

bool removeObjectTemplate(DatabaseEditor& editor, std::u16string_view ownerKind,
                          std::u16string_view ownerName, std::u16string_view templateName,
                          ObjectResult* result, std::u16string* error) {
    const TemplateOwnerKindEntry* kind = findTemplateOwnerKind(ownerKind);
    if (kind == nullptr) {
        setError(error, templateOwnerKindsMessage());
        return false;
    }
    const std::u16string name = v8::base::trim(templateName);
    if (name.empty()) {
        setError(error, u"Не указано имя макета");
        return false;
    }
    std::vector<FileRow> rows;
    std::u16string configText;
    bool configurationCreated = false;
    std::size_t cachesReset = 0;
    if (!loadWorkingConfiguration(editor, &rows, &configText, nullptr, &configurationCreated,
                                  &cachesReset, error)) {
        return false;
    }
    std::u16string ownerUuid;
    std::u16string ownerText;
    if (!findTemplateOwner(rows, configText, *kind, ownerName, &ownerUuid, &ownerText, nullptr,
                           error)) {
        return false;
    }
    std::u16string uuid;
    if (!findTemplateUuid(rows, ownerText, name, &uuid, error)) {
        return false;
    }
    const std::optional<std::u16string> updatedOwner =
        removeTemplateUuid(ownerText, uuid, error);
    if (!updatedOwner.has_value()) {
        return false;
    }
    // Файлы макета: описатель `<uuid>` и части `<uuid>.<n>`.  Имена собираются
    // до правок — после удаления строк их уже не найти.
    const std::vector<std::u16string> names = objectFileNames(rows, uuid);
    const FileRow* ownerRow = findFile(rows, ownerUuid);
    if (ownerRow == nullptr) {
        setError(error, u"В конфигурации нет описателя объекта «" +
                            v8::base::trim(ownerName) + u"»");
        return false;
    }
    const FileRow* versionsRow = nullptr;
    std::u16string versionsText;
    if (!readVersionsRow(rows, &versionsRow, &versionsText, error)) {
        return false;
    }
    std::optional<std::u16string> updatedVersions =
        removeVersionEntries(versionsText, names, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    updatedVersions = upsertVersion(*updatedVersions, ownerUuid, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> ownerPayload = encodePayload(*updatedOwner);
    if (!replaceFileRow(editor, kConfigTable, *ownerRow, v8::storage::deflateStored(ownerPayload),
                        ownerPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(),
                        error)) {
        return false;
    }
    for (const std::u16string& fileName : names) {
        const FileRow* row = findRowData(rows, fileName);
        if (row != nullptr && !editor.deleteRecord(kConfigTable, row->record, error)) {
            return false;
        }
    }
    std::size_t removedCaches = cachesReset;
    if (!resetStructuralCaches(editor, &removedCaches, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = uuid;
        result->name = name;
        result->configurationCreated = configurationCreated;
        result->cachesReset = removedCaches;
    }
    return true;
}

bool readObjectTemplatePayload(const std::filesystem::path& databasePath,
                               std::u16string_view ownerKind, std::u16string_view ownerName,
                               std::u16string_view templateName, std::vector<std::uint8_t>* bytes,
                               std::u16string* error) {
    if (bytes == nullptr) {
        setError(error, u"Не передан приёмник байтов макета");
        return false;
    }
    bytes->clear();
    const TemplateOwnerKindEntry* kind = findTemplateOwnerKind(ownerKind);
    if (kind == nullptr) {
        setError(error, templateOwnerKindsMessage());
        return false;
    }
    const std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    std::vector<FileRow> rows;
    if (currentFileTable(*database, &rows, error) == nullptr) {
        return false;
    }
    std::u16string configText;
    if (!loadConfigRowText(rows, &configText, nullptr, error)) {
        return false;
    }
    std::u16string ownerUuid;
    std::u16string ownerText;
    if (!findTemplateOwner(rows, configText, *kind, ownerName, &ownerUuid, &ownerText, nullptr,
                           error)) {
        return false;
    }
    std::u16string uuid;
    if (!findTemplateUuid(rows, ownerText, templateName, &uuid, error)) {
        return false;
    }
    const FileRow* descriptorRow = findFile(rows, uuid);
    if (descriptorRow == nullptr) {
        setError(error, u"В конфигурации нет описателя макета «" + uuid + u"»");
        return false;
    }
    const std::optional<std::u16string> descriptor = decodePayload(descriptorRow->stored, error);
    if (!descriptor.has_value()) {
        return false;
    }
    const FileRow* payloadRow = findFile(rows, uuid + u".0");
    if (payloadRow == nullptr) {
        return true;
    }
    const std::optional<std::vector<std::uint8_t>> inflated =
        v8::storage::inflateRaw(payloadRow->stored, v8::storage::kDefaultInflateLimit, error);
    if (!inflated.has_value()) {
        return false;
    }
    std::u16string typeNumber = u"0";
    templateTypeNumberFromDescriptor(*descriptor, &typeNumber);
    if (typeNumber == u"1") {
        const std::optional<std::u16string> text = cf::decodeText(*inflated);
        if (!text.has_value()) {
            setError(error, u"Не удалось прочитать текст двоичного макета «" + uuid + u"»");
            return false;
        }
        return parseBinaryPayload(*text, bytes, error);
    }
    *bytes = std::move(*inflated);
    return true;
}

bool writeObjectTemplatePayload(DatabaseEditor& editor, std::u16string_view ownerKind,
                                std::u16string_view ownerName, std::u16string_view templateName,
                                const std::vector<std::uint8_t>& bytes, ObjectResult* result,
                                std::u16string* error) {
    const TemplateOwnerKindEntry* kind = findTemplateOwnerKind(ownerKind);
    if (kind == nullptr) {
        setError(error, templateOwnerKindsMessage());
        return false;
    }
    std::vector<FileRow> rows;
    std::u16string configText;
    bool configurationCreated = false;
    std::size_t cachesReset = 0;
    if (!loadWorkingConfiguration(editor, &rows, &configText, nullptr, &configurationCreated,
                                  &cachesReset, error)) {
        return false;
    }
    std::u16string ownerUuid;
    std::u16string ownerText;
    if (!findTemplateOwner(rows, configText, *kind, ownerName, &ownerUuid, &ownerText, nullptr,
                           error)) {
        return false;
    }
    std::u16string uuid;
    if (!findTemplateUuid(rows, ownerText, templateName, &uuid, error)) {
        return false;
    }
    const FileRow* descriptorRow = findFile(rows, uuid);
    if (descriptorRow == nullptr) {
        setError(error, u"В конфигурации нет описателя макета «" + uuid + u"»");
        return false;
    }
    const std::optional<std::u16string> descriptor = decodePayload(descriptorRow->stored, error);
    if (!descriptor.has_value()) {
        return false;
    }
    std::u16string typeNumber = u"0";
    templateTypeNumberFromDescriptor(*descriptor, &typeNumber);

    std::vector<std::uint8_t> stored;
    if (typeNumber == u"1") {
        stored = encodePayload(renderBinaryPayload(bytes));
    } else {
        stored = bytes;
    }
    const std::u16string fileName = uuid + u".0";
    const FileRow* payloadRow = findFile(rows, fileName);
    const FileRow* versionsRow = nullptr;
    std::u16string versionsText;
    if (!readVersionsRow(rows, &versionsRow, &versionsText, error)) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions =
        upsertVersion(versionsText, fileName, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    if (payloadRow == nullptr) {
        if (!appendFileRow(editor, kConfigTable, fileName, u"0", numberText(stored.size()), u"0",
                           v8::storage::deflateStored(stored), error)) {
            return false;
        }
    } else if (!replaceFileRow(editor, kConfigTable, *payloadRow,
                               v8::storage::deflateStored(stored), stored.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(),
                        error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = uuid;
        result->name = v8::base::trim(templateName);
        result->configurationCreated = configurationCreated;
        result->cachesReset = cachesReset;
    }
    return true;
}
