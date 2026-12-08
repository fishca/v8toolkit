/// Общий движок видов объектов (ADR-0103): поиск описателя объекта в тексте
/// конфигурации, шаблон нового описателя, список класса, `versions` и сброс
/// кэшей.  Вид добавляет только запись в реестре и шаблон — код записи общий.

namespace {

const detail::ObjectKindEntry* findObjectKindEntry(std::u16string_view idOrTitle) {
    const std::u16string target = v8::base::trim(idOrTitle);
    for (const detail::ObjectKindEntry* entry : kObjectKindEntries) {
        if (v8::base::equalsIgnoreCase(entry->id, target) ||
            v8::base::equalsIgnoreCase(entry->title, target) ||
            v8::base::equalsIgnoreCase(entry->pluralTitle, target)) {
            return entry;
        }
    }
    return nullptr;
}

std::u16string unknownObjectKindMessage(std::u16string_view kind) {
    std::u16string message = u"Неизвестный вид объекта: «" + std::u16string(kind) + u"». Доступны:";
    for (const detail::ObjectKindEntry* entry : kObjectKindEntries) {
        message += u" ";
        message += entry->id;
    }
    return message;
}

bool isDigit16(char16_t ch) {
    return ch >= u'0' && ch <= u'9';
}

/// Поля описателя, которые правит движок: имя, синоним и комментарий стоят
/// подряд после заголовка `{<флаг>,<флаг>,<uuid>}` (замер 8.3.27: у группы
/// команд, плана обмена, подписки, задания и критерия порядок один и тот же).
struct ObjectHeader {
    std::size_t nameStart = 0;
    std::size_t nameEnd = 0;
    std::size_t synonymStart = 0;
    std::size_t synonymEnd = 0;
    std::size_t commentStart = 0;
    std::size_t commentEnd = 0;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
};

/// Ищет описатель объекта `uuid` и читает его имя, синоним и комментарий.
/// Заголовок — список `{<цифра>,<цифра>,<uuid>}`; за ним через запятую идут
/// строка имени, список синонима и строка комментария.  Так устроены описатели
/// всех видов, которые пишет движок; если форма не опознана, объект считается
/// неразобранным, а не «пустым».
bool locateObjectHeader(std::u16string_view text, std::u16string_view uuid,
                        ObjectHeader* header, std::u16string* error) {
    std::size_t search = 0;
    while (true) {
        const std::size_t found = text.find(uuid, search);
        if (found == std::u16string_view::npos) {
            break;
        }
        search = found + 1;
        const std::size_t after = found + uuid.size();
        if (found < 5 || after >= text.size() || text[after] != u'}') {
            continue;
        }
        if (text[found - 1] != u',' || !isDigit16(text[found - 2]) ||
            text[found - 3] != u',' || !isDigit16(text[found - 4]) || text[found - 5] != u'{') {
            continue;
        }
        ObjectHeader candidate;
        std::size_t pos = after + 1;
        skipSpace(text, pos);
        if (pos >= text.size() || text[pos] != u',') {
            continue;
        }
        ++pos;
        skipSpace(text, pos);
        candidate.nameStart = pos;
        if (!readQuotedString(text, pos, &candidate.nameEnd, &candidate.name)) {
            continue;
        }
        pos = candidate.nameEnd;
        skipSpace(text, pos);
        if (pos >= text.size() || text[pos] != u',') {
            continue;
        }
        ++pos;
        skipSpace(text, pos);
        if (pos >= text.size() || text[pos] != u'{') {
            continue;
        }
        candidate.synonymStart = pos;
        std::size_t synonymEnd = pos;
        if (!skipElement(text, pos, &synonymEnd, nullptr)) {
            continue;
        }
        candidate.synonymEnd = synonymEnd;
        candidate.synonym = localizedValue(text, candidate.synonymStart, candidate.synonymEnd);
        pos = synonymEnd;
        skipSpace(text, pos);
        if (pos >= text.size() || text[pos] != u',') {
            continue;
        }
        ++pos;
        skipSpace(text, pos);
        candidate.commentStart = pos;
        if (!readQuotedString(text, pos, &candidate.commentEnd, &candidate.comment)) {
            continue;
        }
        if (header != nullptr) {
            *header = std::move(candidate);
        }
        return true;
    }
    setError(error, u"В тексте объекта нет описателя " + std::u16string(uuid));
    return false;
}

/// Заполнители шаблона: `@KEY@` заменяется значением, имя начинается с буквы.
/// Незакрытый или неизвестный заполнитель — ошибка шаблона, а не тихая запись
/// мусора в конфигурацию.
bool applyObjectPlaceholders(
    std::u16string_view text,
    const std::vector<std::pair<std::u16string, std::u16string>>& values,
    std::u16string* out, std::u16string* error) {
    out->clear();
    out->reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] != u'@') {
            out->push_back(text[i]);
            ++i;
            continue;
        }
        const std::size_t close = text.find(u'@', i + 1);
        if (close == std::u16string_view::npos) {
            setError(error, u"Незакрытый заполнитель в шаблоне вида объекта");
            return false;
        }
        const std::u16string key(text.substr(i + 1, close - i - 1));
        bool found = false;
        for (const auto& [name, value] : values) {
            if (name == key) {
                out->append(value);
                found = true;
                break;
            }
        }
        if (!found) {
            setError(error, u"Неизвестный заполнитель «@" + key + u"@» в шаблоне вида объекта");
            return false;
        }
        i = close + 1;
    }
    return true;
}

/// Часть шаблона описателя: литеральный текст или заполнитель `@KEY@`.
struct ObjectTemplatePart {
    bool placeholder = false;
    std::u16string text;
};

/// Шаблон режется на литералы и заполнители: по литералам значение свойства
/// находится в тексте описателя, прочитанного из конфигурации.
bool splitObjectTemplate(std::u16string_view text, std::vector<ObjectTemplatePart>* parts,
                         std::u16string* error) {
    parts->clear();
    std::size_t i = 0;
    std::size_t literalStart = 0;
    while (i < text.size()) {
        if (text[i] != u'@') {
            ++i;
            continue;
        }
        const std::size_t close = text.find(u'@', i + 1);
        if (close == std::u16string_view::npos) {
            setError(error, u"Незакрытый заполнитель в шаблоне вида объекта");
            return false;
        }
        if (literalStart < i) {
            parts->push_back({false, std::u16string(text.substr(literalStart, i - literalStart))});
        }
        const std::u16string key(text.substr(i + 1, close - i - 1));
        if (key.empty()) {
            setError(error, u"Пустой заполнитель в шаблоне вида объекта");
            return false;
        }
        parts->push_back({true, key});
        i = close + 1;
        literalStart = i;
    }
    if (literalStart < text.size()) {
        parts->push_back({false, std::u16string(text.substr(literalStart))});
    }
    return true;
}

/// Свойство, найденное в тексте описателя: границы значения в тексте и само
/// значение в том виде, как его хранит конфигурация (обычно число платформы).
struct CapturedObjectProperty {
    std::u16string key;
    std::size_t start = 0;
    std::size_t end = 0;
    std::u16string value;
};

/// Конец значения, которое само является списком `{…}`: скобки считаются с
/// учётом строк (в 1C строка — `"…"`, удвоенная кавычка внутри строки — это
/// кавычка).  Такой границей читается значение-список ссылок, в котором есть
/// запятые, неотличимые от литерала шаблона.
std::size_t balancedValueEnd(std::u16string_view text, std::size_t start, bool* ok) {
    int depth = 0;
    bool quoted = false;
    for (std::size_t i = start; i < text.size(); ++i) {
        const char16_t ch = text[i];
        if (quoted) {
            if (ch == u'"') {
                if (i + 1 < text.size() && text[i + 1] == u'"') {
                    ++i;
                    continue;
                }
                quoted = false;
            }
            continue;
        }
        if (ch == u'"') {
            quoted = true;
        } else if (ch == u'{') {
            ++depth;
        } else if (ch == u'}') {
            --depth;
            if (depth == 0) {
                *ok = true;
                return i + 1;
            }
        }
    }
    *ok = false;
    return text.size();
}

/// Ищет литерал шаблона в тексте описателя, не различая переводы строк: 1C
/// пишет описатели с `\r\n`, а шаблоны вида — с `\n`, и на смысл описателя это
/// не влияет.  Возвращает границы литерала в тексте: начало и позицию сразу
/// после него.
std::optional<std::pair<std::size_t, std::size_t>> findTemplateLiteral(
    std::u16string_view text, std::u16string_view literal, std::size_t from) {
    for (std::size_t start = from; start < text.size(); ++start) {
        std::size_t ti = start;
        std::size_t li = 0;
        while (li < literal.size()) {
            while (ti < text.size() && text[ti] == u'\r') {
                ++ti;
            }
            if (ti >= text.size() || text[ti] != literal[li]) {
                break;
            }
            ++ti;
            ++li;
        }
        if (li == literal.size()) {
            while (ti < text.size() && text[ti] == u'\r') {
                ++ti;
            }
            return std::make_pair(start, ti);
        }
    }
    return std::nullopt;
}

/// Находит значения свойств в тексте описателя по литералам шаблона: литералы
/// идут в том же порядке, что и в описателе, поэтому значение свойства — текст
/// между концом предыдущего литерала и началом следующего.  Значение, которое
/// начинается с `{`, читается по сбалансированным скобкам: списки ссылок и
/// локализованные строки содержат запятые, совпадающие с литералом-разделителем.
/// Текст, не совпавший с шаблоном, — ошибка: правка по неверным границам
/// испортила бы описатель.
bool captureObjectProperties(std::u16string_view text, std::u16string_view templateText,
                             std::vector<CapturedObjectProperty>* properties,
                             std::u16string* error) {
    properties->clear();
    std::vector<ObjectTemplatePart> parts;
    if (!splitObjectTemplate(templateText, &parts, error)) {
        return false;
    }
    std::size_t pos = 0;
    std::u16string pendingKey;
    std::size_t pendingStart = 0;
    for (const ObjectTemplatePart& part : parts) {
        if (part.placeholder) {
            if (!pendingKey.empty()) {
                setError(error, u"Два заполнителя подряд в шаблоне вида объекта");
                return false;
            }
            pendingKey = part.text;
            pendingStart = pos;
            continue;
        }
        if (!pendingKey.empty()) {
            std::size_t valueEnd = std::u16string_view::npos;
            std::size_t probe = pos;
            while (probe < text.size() && (text[probe] == u' ' || text[probe] == u'\t' ||
                                           text[probe] == u'\r' || text[probe] == u'\n')) {
                ++probe;
            }
            if (probe < text.size() && text[probe] == u'{') {
                bool balanced = false;
                const std::size_t end = balancedValueEnd(text, probe, &balanced);
                if (balanced) {
                    valueEnd = end;
                }
            }
            if (valueEnd != std::u16string_view::npos) {
                CapturedObjectProperty captured;
                captured.key = pendingKey;
                captured.start = pos;
                captured.end = valueEnd;
                captured.value =
                    v8::base::trim(std::u16string(text.substr(pos, valueEnd - pos)));
                properties->push_back(std::move(captured));
                pendingKey.clear();
                pos = valueEnd;
            }
        }
        const std::optional<std::pair<std::size_t, std::size_t>> literal =
            findTemplateLiteral(text, part.text, pos);
        if (!literal.has_value()) {
            setError(error, u"Текст описателя не совпадает с шаблоном вида объекта");
            return false;
        }
        if (!pendingKey.empty()) {
            CapturedObjectProperty captured;
            captured.key = pendingKey;
            captured.start = pendingStart;
            captured.end = literal->first;
            captured.value =
                v8::base::trim(std::u16string(text.substr(pos, literal->first - pos)));
            properties->push_back(std::move(captured));
            pendingKey.clear();
        }
        pos = literal->second;
    }
    if (!pendingKey.empty()) {
        CapturedObjectProperty captured;
        captured.key = pendingKey;
        captured.start = pendingStart;
        captured.end = text.size();
        captured.value = v8::base::trim(std::u16string(text.substr(pos)));
        properties->push_back(std::move(captured));
    }
    return true;
}

void appendDefaultPlaceholders(
    std::u16string_view defaults,
    std::vector<std::pair<std::u16string, std::u16string>>* values) {
    std::size_t start = 0;
    while (start <= defaults.size()) {
        const std::size_t semi = defaults.find(u';', start);
        const std::u16string_view item =
            defaults.substr(start, semi == std::u16string_view::npos ? std::u16string_view::npos
                                                                     : semi - start);
        if (!item.empty()) {
            const std::size_t equal = item.find(u'=');
            if (equal != std::u16string_view::npos) {
                values->emplace_back(std::u16string(item.substr(0, equal)),
                                     std::u16string(item.substr(equal + 1)));
            }
        }
        if (semi == std::u16string_view::npos) {
            break;
        }
        start = semi + 1;
    }
}

/// Заполнители, которые платформа заполняет сгенерированными идентификаторами
/// (TypeId/ValueId порождённого типа): значение — новый UUID при каждом
/// создании, ключи перечислены через `;`.
void appendGeneratedPlaceholders(
    std::u16string_view keys,
    std::vector<std::pair<std::u16string, std::u16string>>* values) {
    std::size_t start = 0;
    while (start <= keys.size()) {
        const std::size_t semi = keys.find(u';', start);
        const std::u16string_view item =
            keys.substr(start, semi == std::u16string_view::npos ? std::u16string_view::npos
                                                                 : semi - start);
        if (!item.empty()) {
            values->emplace_back(std::u16string(item), v8::base::Guid::generate().toString());
        }
        if (semi == std::u16string_view::npos) {
            break;
        }
        start = semi + 1;
    }
}

/// Свойство вида по ключу заполнителя (`CATEGORY`, `category`); nullptr —
/// такого свойства у вида нет.
const detail::ObjectKindPropertyEntry* findKindProperty(const detail::ObjectKindEntry& entry,
                                                        std::u16string_view key) {
    const std::u16string target = v8::base::trim(key);
    for (const detail::ObjectKindPropertyEntry& property : entry.properties) {
        if (v8::base::equalsIgnoreCase(property.key, target)) {
            return &property;
        }
    }
    return nullptr;
}

/// Payload-файл вида по суффиксу (`0`, `2`); суффикс с точкой тоже принимается.
const detail::ObjectKindPayloadEntry* findKindPayload(const detail::ObjectKindEntry& entry,
                                                      std::u16string_view suffix) {
    std::u16string target = v8::base::trim(suffix);
    if (!target.empty() && target.front() == u'.') {
        target.erase(target.begin());
    }
    for (const detail::ObjectKindPayloadEntry& payload : entry.payloads) {
        if (payload.suffix == target) {
            return &payload;
        }
    }
    return nullptr;
}

/// Подсказка для неизвестного суффикса: какие payload-файлы есть у вида.
std::u16string unknownPayloadMessage(const detail::ObjectKindEntry& entry,
                                     std::u16string_view suffix) {
    std::u16string message = u"У вида «" + std::u16string(entry.title) +
                             u"» нет payload-файла «" + v8::base::trim(suffix) + u"». Доступны:";
    for (const detail::ObjectKindPayloadEntry& payload : entry.payloads) {
        message += u" ";
        message += payload.suffix;
        message += u" (";
        message += payload.title;
        message += u")";
    }
    if (entry.payloads.empty()) {
        message += u" вид пишет только описатель";
    }
    return message;
}

/// Состояние конфигурации, по которому разрешается путь ссылки: файлы `CONFIG`
/// (описатели объектов) и текст корня (списки классов коллекций, ADR-0105).
struct ObjectReferenceScope {
    ObjectReferenceScope(const std::vector<FileRow>* fileRows, const std::u16string* rootText)
        : rows(fileRows), configText(rootText) {}

    const std::vector<FileRow>* rows = nullptr;
    const std::u16string* configText = nullptr;
    /// Кэш «TypeId ссылки → путь объекта» для набора типов определяемого типа
    /// (ADR-0106): строится один раз на операцию чтения, иначе каждый
    /// определяемый тип перечитывал бы описатели всех справочников и документов.
    mutable std::map<std::u16string, std::u16string> typeIdPaths;
    mutable bool typeIndexBuilt = false;
};

const ReferenceKindEntry* findReferenceKindById(std::u16string_view id) {
    for (const ReferenceKindEntry& entry : kReferenceKindEntries) {
        if (v8::base::equalsIgnoreCase(entry.id, id)) {
            return &entry;
        }
    }
    return nullptr;
}

/// Текст без пробелов: русские названия видов в пути пишут и с пробелом
/// (`Регистр сведений`), и слитно (`РегистрСведений`, ADR-0097).
std::u16string withoutSpaces(std::u16string_view text) {
    std::u16string result;
    result.reserve(text.size());
    for (const char16_t ch : text) {
        if (ch != u' ' && ch != u'\t' && ch != u'\r' && ch != u'\n') {
            result.push_back(ch);
        }
    }
    return result;
}

/// Вид по префиксу пути ссылки: английское имя (`Catalog`), русское название
/// (`Справочник`) или слитная форма (`РегистрСведений`); nullptr — вид не
/// участвует в путях ссылок.
const ReferenceKindEntry* findReferenceKindByPrefix(std::u16string_view prefix) {
    if (const ReferenceKindEntry* entry = findReferenceKindById(prefix); entry != nullptr) {
        return entry;
    }
    const std::u16string compact = withoutSpaces(prefix);
    if (compact.empty()) {
        return nullptr;
    }
    for (const ReferenceKindEntry& entry : kReferenceKindEntries) {
        const cf::CategoryInfo* info = cf::category(entry.collectionUuid);
        if (info == nullptr) {
            continue;
        }
        if (v8::base::equalsIgnoreCase(compact, withoutSpaces(info->typeTitle)) ||
            v8::base::equalsIgnoreCase(compact, withoutSpaces(info->title))) {
            return &entry;
        }
    }
    return nullptr;
}

/// Список английских имён видов через `;`, как их называет путь ссылки.
std::vector<std::u16string> referenceKindIds(std::u16string_view list) {
    std::vector<std::u16string> ids;
    std::size_t start = 0;
    while (start <= list.size()) {
        const std::size_t semi = list.find(u';', start);
        const std::u16string item = v8::base::trim(
            std::u16string(list.substr(start, semi == std::u16string_view::npos
                                                  ? std::u16string_view::npos
                                                  : semi - start)));
        if (!item.empty()) {
            ids.push_back(item);
        }
        if (semi == std::u16string_view::npos) {
            break;
        }
        start = semi + 1;
    }
    return ids;
}

/// Текст описателя объекта по UUID; пусто, если файла нет или он не читается.
std::optional<std::u16string> objectDescriptorText(const ObjectReferenceScope& scope,
                                                   std::u16string_view uuid) {
    if (scope.rows == nullptr) {
        return std::nullopt;
    }
    const FileRow* row = findFile(*scope.rows, uuid);
    if (row == nullptr) {
        return std::nullopt;
    }
    return decodePayload(row->stored, nullptr);
}

/// Имя объекта по его UUID из описателя `uuid`; пусто, если описатель не
/// читается или заголовок не опознан.
std::optional<std::u16string> objectNameByUuid(const ObjectReferenceScope& scope,
                                               std::u16string_view uuid) {
    const std::optional<std::u16string> text = objectDescriptorText(scope, uuid);
    if (!text.has_value()) {
        return std::nullopt;
    }
    ObjectHeader header;
    if (!locateObjectHeader(*text, uuid, &header, nullptr)) {
        return std::nullopt;
    }
    return header.name;
}

/// UUID объекта внутри списка класса коллекции вида.
std::optional<std::u16string> objectUuidByName(const ObjectReferenceScope& scope,
                                               const ReferenceKindEntry& kind,
                                               std::u16string_view name) {
    if (scope.configText == nullptr) {
        return std::nullopt;
    }
    std::u16string listError;
    const std::vector<std::u16string> uuids =
        classListUuids(*scope.configText, kind.collectionUuid, &listError);
    if (!listError.empty()) {
        return std::nullopt;
    }
    for (const std::u16string& candidate : uuids) {
        const std::optional<std::u16string> found = objectNameByUuid(scope, candidate);
        if (found.has_value() && v8::base::equalsIgnoreCase(*found, name)) {
            return candidate;
        }
    }
    return std::nullopt;
}

/// Путь объекта по UUID (`Catalog.Организации`); пусто, если UUID не найден ни
/// в одной коллекции вида.
std::optional<std::u16string> objectPathByUuid(const ObjectReferenceScope& scope,
                                               std::u16string_view uuid) {
    if (scope.configText == nullptr) {
        return std::nullopt;
    }
    for (const ReferenceKindEntry& entry : kReferenceKindEntries) {
        std::u16string listError;
        const std::vector<std::u16string> uuids =
            classListUuids(*scope.configText, entry.collectionUuid, &listError);
        if (!listError.empty()) {
            continue;
        }
        const bool listed =
            std::any_of(uuids.begin(), uuids.end(), [&](const std::u16string& candidate) {
                return v8::base::equalsIgnoreCase(candidate, uuid);
            });
        if (!listed) {
            continue;
        }
        const std::optional<std::u16string> name = objectNameByUuid(scope, uuid);
        if (!name.has_value()) {
            return std::nullopt;
        }
        return std::u16string(entry.id) + u"." + *name;
    }
    return std::nullopt;
}

/// Проверяет, вправе ли свойство ссылаться на вид: `referenceKinds` — список
/// английских имён, пусто — любой вид.
bool referenceKindAllowed(const detail::ObjectKindPropertyEntry& property,
                          const ReferenceKindEntry& kind) {
    const std::vector<std::u16string> allowed = referenceKindIds(property.referenceKinds);
    if (allowed.empty()) {
        return true;
    }
    for (const std::u16string& id : allowed) {
        if (v8::base::equalsIgnoreCase(id, kind.id)) {
            return true;
        }
    }
    return false;
}

/// UUID объекта, на который указывает путь ссылки.  Вложенные объекты
/// (`Catalog.Организации.Attribute.ВалютныйУчет`) движок пока не разбирает:
/// реквизит живёт в таблице состава описателя, и угадывать его по имени
/// опасно, поэтому такой путь отклоняется, а не разрешается наугад (ADR-0105).
bool resolveReferencePath(const detail::ObjectKindPropertyEntry& property,
                         const ObjectReferenceScope& scope, std::u16string_view rawPath,
                         std::u16string* uuid, std::u16string* error) {
    const std::u16string path = v8::base::trim(rawPath);
    if (path.empty()) {
        setError(error, u"Пустая ссылка в свойстве «" + std::u16string(property.title) + u"»");
        return false;
    }
    const std::size_t dot = path.find(u'.');
    if (dot == std::u16string::npos) {
        setError(error, u"Ссылка «" + path +
                            u"» задана без вида объекта: нужен путь вида Catalog.Организации");
        return false;
    }
    const std::u16string prefix = v8::base::trim(path.substr(0, dot));
    const std::u16string name = v8::base::trim(path.substr(dot + 1));
    if (name.find(u'.') != std::u16string::npos) {
        setError(error, u"Ссылка «" + path +
                            u"»: вложенные объекты (реквизиты и измерения) пока не "
                            u"поддерживаются — укажите объект метаданных");
        return false;
    }
    const ReferenceKindEntry* kind = findReferenceKindByPrefix(prefix);
    if (kind == nullptr) {
        setError(error, u"Неизвестный вид «" + prefix + u"» в ссылке «" + path +
                            u"». Вид пишется как в пути XML: Catalog, Document, "
                            u"Constant, InformationRegister, FunctionalOption");
        return false;
    }
    if (!referenceKindAllowed(property, *kind)) {
        std::u16string allowed;
        for (const std::u16string& id : referenceKindIds(property.referenceKinds)) {
            if (!allowed.empty()) {
                allowed += u", ";
            }
            allowed += id;
        }
        setError(error, u"Ссылка «" + path + u"»: свойство «" + std::u16string(property.title) +
                            u"» принимает только виды " + allowed);
        return false;
    }
    const std::optional<std::u16string> found = objectUuidByName(scope, *kind, name);
    if (!found.has_value()) {
        setError(error, u"Объект «" + path + u"» не найден в конфигурации");
        return false;
    }
    *uuid = *found;
    return true;
}

/// Текст одного элемента списка ссылок: шаблон элемента с UUID вместо `@REF@`.
bool appendReferenceItem(std::u16string_view itemTemplate, std::u16string_view uuid,
                         std::u16string* out, std::u16string* error) {
    const std::size_t ref = itemTemplate.find(u"@REF@");
    if (ref == std::u16string_view::npos) {
        setError(error, u"Шаблон элемента списка ссылок не содержит @REF@");
        return false;
    }
    out->append(itemTemplate.substr(0, ref));
    out->append(uuid);
    out->append(itemTemplate.substr(ref + 5));
    return true;
}

/// Текст значения-списка ссылок: `{0,0}` у пустого списка и
/// `{0,N,<элемент>,…}` у непустого — ровно так платформа пишет использование
/// параметра и состав функциональной опции (замер ADR-0104).
bool renderReferenceList(const std::vector<std::u16string>& uuids,
                         std::u16string_view itemTemplate, std::u16string* value,
                         std::u16string* error) {
    value->assign(u"{0,");
    value->append(numberText(uuids.size()));
    if (uuids.empty()) {
        value->push_back(u'}');
        return true;
    }
    value->append(u",\n");
    for (std::size_t i = 0; i < uuids.size(); ++i) {
        if (i > 0) {
            value->append(u",\n");
        }
        if (!appendReferenceItem(itemTemplate, uuids[i], value, error)) {
            return false;
        }
    }
    value->append(u"\n}");
    return true;
}

/// Текст без `\r`: описатели платформа пишет с CRLF, а сравниваются они с
/// шаблонами, записанными с LF.
std::u16string withoutCarriageReturns(std::u16string_view text) {
    std::u16string result;
    result.reserve(text.size());
    for (const char16_t ch : text) {
        if (ch != u'\r') {
            result.push_back(ch);
        }
    }
    return result;
}

/// Тот же текст с CRLF: правка описателя, записанного платформой, не должна
/// делать файл разнородным.
std::u16string withCarriageReturns(std::u16string_view text) {
    std::u16string result;
    result.reserve(text.size() + text.size() / 16);
    for (const char16_t ch : text) {
        if (ch == u'\n') {
            result.push_back(u'\r');
        }
        result.push_back(ch);
    }
    return result;
}

/// UUID из текста значения-списка по литералам шаблона элемента: значение
/// читается теми же границами, которыми писалось.
void captureReferenceList(std::u16string_view value, std::u16string_view itemTemplate,
                          std::vector<std::u16string>* uuids) {
    uuids->clear();
    const std::size_t ref = itemTemplate.find(u"@REF@");
    if (ref == std::u16string_view::npos) {
        return;
    }
    const std::u16string flat = withoutCarriageReturns(value);
    const std::u16string_view text = flat;
    const std::u16string_view prefix = itemTemplate.substr(0, ref);
    const std::u16string_view suffix = itemTemplate.substr(ref + 5);
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t start = text.find(prefix, pos);
        if (start == std::u16string_view::npos) {
            return;
        }
        const std::size_t textStart = start + prefix.size();
        std::size_t textEnd = text.find(suffix, textStart);
        if (textEnd == std::u16string_view::npos) {
            return;
        }
        if (textEnd < textStart) {
            textEnd = textStart;
        }
        const std::u16string candidate =
            v8::base::trim(std::u16string(text.substr(textStart, textEnd - textStart)));
        if (v8::base::Guid::parse(candidate).has_value()) {
            uuids->push_back(candidate);
        }
        pos = textEnd + suffix.size();
    }
}

/// Где в заголовке описателя вида лежит TypeId его ссылочного типа
/// (ADR-0106); nullptr — вид не может быть типом определяемого типа.
const ReferenceTypeIdPositionEntry* findTypeIdPosition(std::u16string_view kindId) {
    for (const ReferenceTypeIdPositionEntry& entry : kReferenceTypeIdPositions) {
        if (v8::base::equalsIgnoreCase(entry.kindId, kindId)) {
            return &entry;
        }
    }
    return nullptr;
}

/// TypeId ссылочного типа из текста описателя: заголовок
/// `{<служебное число>,<TypeId>,<ValueId>,…}` — второе `{` описателя.  Сколько
/// UUID пропустить до нужного, задаёт `uuidsBefore`.  Пустая строка — заголовок
/// не опознан, а не «нулевой» TypeId (ADR-0106).
std::u16string referenceTypeIdFromDescriptor(std::u16string_view text,
                                             std::size_t uuidsBefore) {
    const std::size_t first = text.find(u'{');
    if (first == std::u16string_view::npos) {
        return {};
    }
    const std::size_t second = text.find(u'{', first + 1);
    if (second == std::u16string_view::npos) {
        return {};
    }
    std::size_t pos = second + 1;
    skipSpace(text, pos);
    const std::size_t markerStart = pos;
    while (pos < text.size() && isDigit16(text[pos])) {
        ++pos;
    }
    if (pos == markerStart) {
        return {};
    }
    skipSpace(text, pos);
    if (pos >= text.size() || text[pos] != u',') {
        return {};
    }
    ++pos;
    for (std::size_t i = 0; i <= uuidsBefore; ++i) {
        skipSpace(text, pos);
        if (pos + 36 > text.size()) {
            return {};
        }
        const std::u16string candidate(text.substr(pos, 36));
        if (!v8::base::Guid::parse(candidate).has_value()) {
            return {};
        }
        if (i == uuidsBefore) {
            return candidate;
        }
        pos += 36;
        skipSpace(text, pos);
        if (pos >= text.size() || text[pos] != u',') {
            return {};
        }
        ++pos;
    }
    return {};
}

/// TypeId ссылочного типа объекта: `Catalog.Товары` → TypeId `CatalogRef.Товары`.
bool objectReferenceTypeId(const ObjectReferenceScope& scope, const ReferenceKindEntry& kind,
                           std::u16string_view uuid, std::u16string* typeId,
                           std::u16string* error) {
    const ReferenceTypeIdPositionEntry* position = findTypeIdPosition(kind.id);
    if (position == nullptr) {
        setError(error, u"Вид «" + std::u16string(kind.id) +
                            u"» не может быть типом определяемого типа: у него нет "
                            u"ссылочного типа");
        return false;
    }
    const std::optional<std::u16string> text = objectDescriptorText(scope, uuid);
    if (!text.has_value()) {
        setError(error, u"Не удалось прочитать описатель объекта для типа");
        return false;
    }
    std::u16string found = referenceTypeIdFromDescriptor(*text, position->uuidsBefore);
    if (found.empty()) {
        const std::optional<std::u16string> name = objectNameByUuid(scope, uuid);
        std::u16string path = std::u16string(kind.id);
        if (name.has_value()) {
            path += u"." + *name;
        }
        setError(error, u"Не удалось найти TypeId ссылочного типа «" + path +
                            u"» в заголовке описателя");
        return false;
    }
    *typeId = std::move(found);
    return true;
}

/// Кэш «TypeId ссылки → путь объекта»: один проход по всем видам, у которых
/// есть ссылочный тип, на операцию чтения (ADR-0106).
void buildTypeIdPathIndex(const ObjectReferenceScope& scope) {
    if (scope.typeIndexBuilt) {
        return;
    }
    scope.typeIndexBuilt = true;
    if (scope.configText == nullptr || scope.rows == nullptr) {
        return;
    }
    for (const ReferenceKindEntry& entry : kReferenceKindEntries) {
        const ReferenceTypeIdPositionEntry* position = findTypeIdPosition(entry.id);
        if (position == nullptr) {
            continue;
        }
        std::u16string listError;
        const std::vector<std::u16string> uuids =
            classListUuids(*scope.configText, entry.collectionUuid, &listError);
        if (!listError.empty()) {
            continue;
        }
        for (const std::u16string& uuid : uuids) {
            const std::optional<std::u16string> text = objectDescriptorText(scope, uuid);
            if (!text.has_value()) {
                continue;
            }
            const std::u16string typeId =
                referenceTypeIdFromDescriptor(*text, position->uuidsBefore);
            if (typeId.empty()) {
                continue;
            }
            const std::optional<std::u16string> name = objectNameByUuid(scope, uuid);
            if (!name.has_value()) {
                continue;
            }
            scope.typeIdPaths.emplace(typeId, std::u16string(entry.id) + u"." + *name);
        }
    }
}

/// Путь объекта по TypeId его ссылочного типа (`Catalog.Товары`); пусто —
/// TypeId не найден (например, примитивный или классовый тип).
std::optional<std::u16string> typeIdToObjectPath(const ObjectReferenceScope& scope,
                                                 std::u16string_view typeId) {
    buildTypeIdPathIndex(scope);
    const auto found = scope.typeIdPaths.find(std::u16string(typeId));
    if (found == scope.typeIdPaths.end()) {
        return std::nullopt;
    }
    return found->second;
}

/// TypeId из значения-набора типов `{"Pattern",{"#",<TypeId>},…}`: строки и
/// прочие типы (примитивы, классовые) пропускаются, UUID дедуплицируются.
void captureTypeSetIds(std::u16string_view value, std::vector<std::u16string>* typeIds) {
    typeIds->clear();
    const std::u16string flat = withoutCarriageReturns(value);
    const std::u16string_view text = flat;
    constexpr std::u16string_view prefix = u"{\"#\",";
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t found = text.find(prefix, pos);
        if (found == std::u16string_view::npos) {
            return;
        }
        std::size_t start = found + prefix.size();
        skipSpace(text, start);
        if (start + 36 <= text.size()) {
            const std::u16string candidate(text.substr(start, 36));
            if (v8::base::Guid::parse(candidate).has_value() &&
                std::find(typeIds->begin(), typeIds->end(), candidate) == typeIds->end()) {
                typeIds->push_back(candidate);
            }
        }
        pos = found + prefix.size();
    }
}

/// Значение «Тип» определяемого типа так, как его видит диалог и CLI: пути
/// объектов через `; `.  Неизвестный TypeId показывается как есть, а набор без
/// ссылочных типов (примитивы) — одной строкой, чтобы поле свойства не
/// разъезжалось на несколько строк, но данные не терялись.
std::u16string typeSetDisplayValue(const ObjectReferenceScope& scope,
                                   const std::u16string& stored) {
    std::vector<std::u16string> typeIds;
    captureTypeSetIds(stored, &typeIds);
    if (typeIds.empty()) {
        std::u16string compact;
        bool pendingSpace = false;
        for (const char16_t ch : stored) {
            if (ch == u' ' || ch == u'\t' || ch == u'\n' || ch == u'\r') {
                pendingSpace = !compact.empty();
                continue;
            }
            if (pendingSpace) {
                if (ch != u'}' && ch != u']' && ch != u',' && ch != u';') {
                    compact.push_back(u' ');
                }
                pendingSpace = false;
            }
            compact.push_back(ch);
        }
        return compact;
    }
    std::u16string result;
    for (const std::u16string& typeId : typeIds) {
        if (!result.empty()) {
            result += u"; ";
        }
        result += typeIdToObjectPath(scope, typeId).value_or(typeId);
    }
    return result;
}

/// Значение свойства так, как его видит диалог и CLI: ссылка — путь объекта,
/// список — пути через `; `.  Неразрешённый UUID показывается как есть, чтобы
/// не терять данные ссылки, которую движок не знает.
std::u16string referenceDisplayValue(const detail::ObjectKindPropertyEntry& property,
                                     const ObjectReferenceScope& scope,
                                     const std::u16string& stored) {
    if (property.kind == ObjectPropertyKind::Reference) {
        const std::u16string trimmed = v8::base::trim(stored);
        const std::optional<std::u16string> path = objectPathByUuid(scope, trimmed);
        return path.value_or(trimmed);
    }
    if (property.kind == ObjectPropertyKind::ReferenceList) {
        std::vector<std::u16string> uuids;
        captureReferenceList(stored, property.itemTemplate, &uuids);
        std::u16string result;
        for (const std::u16string& uuid : uuids) {
            if (!result.empty()) {
                result += u"; ";
            }
            result += objectPathByUuid(scope, uuid).value_or(uuid);
        }
        return result;
    }
    if (property.kind == ObjectPropertyKind::TypeList) {
        return typeSetDisplayValue(scope, stored);
    }
    return stored;
}

/// Пустое ли значение свойства — для проверки обязательных свойств: у ссылки
/// пустой UUID, у списка — ни одного элемента.
bool objectPropertyValueMissing(const detail::ObjectKindPropertyEntry& property,
                                std::u16string_view value) {
    if (property.kind == ObjectPropertyKind::ReferenceList) {
        std::vector<std::u16string> uuids;
        captureReferenceList(value, property.itemTemplate, &uuids);
        return uuids.empty();
    }
    if (property.kind == ObjectPropertyKind::TypeList) {
        std::vector<std::u16string> typeIds;
        captureTypeSetIds(value, &typeIds);
        return typeIds.empty();
    }
    return v8::base::trim(std::u16string(value)).empty();
}

/// Пути в значении-списке: элементы разделяются `;` или `,`; пустое значение —
/// пустой список, так очищается необязательный состав.
std::vector<std::u16string> splitReferenceList(std::u16string_view value) {
    std::vector<std::u16string> items;
    std::u16string current;
    for (const char16_t ch : value) {
        if (ch == u';' || ch == u',') {
            const std::u16string item = v8::base::trim(current);
            if (!item.empty()) {
                items.push_back(item);
            }
            current.clear();
            continue;
        }
        current.push_back(ch);
    }
    const std::u16string item = v8::base::trim(current);
    if (!item.empty()) {
        items.push_back(item);
    }
    return items;
}

/// Текст набора типов: `{"Pattern",\n{"#",<TypeId>},\n…\n}` — ровно так
/// платформа пишет определяемый тип (замер ADR-0106).  Пустой набор сюда не
/// попадает: свойство «Тип» обязательное.
std::u16string renderTypeSet(const std::vector<std::u16string>& typeIds) {
    std::u16string value = u"{\"Pattern\"";
    for (const std::u16string& typeId : typeIds) {
        value += u",\n{\"#\",";
        value += typeId;
        value += u'}';
    }
    value += u"\n}";
    return value;
}

/// Значение свойства «Тип»: каждый путь переводится в TypeId ссылочного типа
/// цели, повторные типы схлопываются.  Вид, у которого нет ссылочного типа,
/// отклоняется с подсказкой, а не пишется наугад (ADR-0106).  Значение в форме
/// описателя (`{"Pattern",…}`) принимается как есть: так диалог возвращает
/// неизменённую настройку и работают скрипты, читающие описатель.
bool resolveTypeSetValue(const detail::ObjectKindPropertyEntry& property,
                         const ObjectReferenceScope& scope, std::u16string_view rawValue,
                         std::u16string* value, std::u16string* error) {
    const std::u16string trimmed = v8::base::trim(std::u16string(rawValue));
    if (trimmed.rfind(u"{\"Pattern\"", 0) == 0) {
        *value = trimmed;
        return true;
    }
    std::vector<std::u16string> typeIds;
    for (const std::u16string& item : splitReferenceList(rawValue)) {
        std::u16string uuid;
        if (!resolveReferencePath(property, scope, item, &uuid, error)) {
            return false;
        }
        const std::u16string path = v8::base::trim(item);
        const std::size_t dot = path.find(u'.');
        const ReferenceKindEntry* kind =
            findReferenceKindByPrefix(v8::base::trim(path.substr(0, dot)));
        if (kind == nullptr) {
            setError(error, u"Неизвестный вид в типе «" + path + u"»");
            return false;
        }
        if (findTypeIdPosition(kind->id) == nullptr) {
            setError(error, u"Вид «" + std::u16string(kind->id) +
                                u"» не может быть типом определяемого типа: поддерживаются "
                                u"ссылочные типы Catalog, Document, Enum, ExchangePlan, "
                                u"ChartOfCharacteristicTypes и DefinedType");
            return false;
        }
        std::u16string typeId;
        if (!objectReferenceTypeId(scope, *kind, uuid, &typeId, error)) {
            return false;
        }
        if (std::find(typeIds.begin(), typeIds.end(), typeId) == typeIds.end()) {
            typeIds.push_back(std::move(typeId));
        }
    }
    *value = renderTypeSet(typeIds);
    return true;
}

/// Шаблон, по которому читаются настраиваемые свойства.  У видов с полями и
/// большими блоками хвост описателя при создании заменяется, поэтому свойства
/// читаются по префиксу шаблона до первого изменяемого блока (ADR-0118,
/// ADR-0119).
std::u16string_view propertyCaptureTemplate(const detail::ObjectKindEntry& entry) {
    std::u16string_view templateText = entry.templateText;
    if (std::u16string_view(entry.id) == u"InformationRegister") {
        // Поля регистра заменяют пустые коллекции шаблона, поэтому хвост
        // описателя не совпадает с шаблоном; свойства лежат до `},6,`.
        const std::size_t end = templateText.find(u"},6,");
        if (end != std::u16string_view::npos) {
            templateText = templateText.substr(0, end + 4);
        }
    } else if (std::u16string_view(entry.id) == u"AccumulationRegister") {
        // Блок стандартных реквизитов собирается при записи и у остатков и
        // оборотов разный; свойства лежат до него.
        const std::size_t end = templateText.find(u"@STANDARDATTRIBUTES@");
        if (end != std::u16string_view::npos) {
            templateText = templateText.substr(0, end);
        }
    } else if (std::u16string_view(entry.id) == u"AccountingRegister") {
        // Заголовок регистра бухгалтерии короче на один элемент при нулевой
        // длине корректировки периода, поэтому версия заголовка и порождаемые
        // типы в захват не входят: свойства лежат в блоке `{0,{3,…}}`.
        const std::size_t start = templateText.find(u"{0,\n{3,");
        const std::size_t end = templateText.find(u"@STANDARDATTRIBUTES@");
        if (start != std::u16string_view::npos && end != std::u16string_view::npos &&
            start < end) {
            templateText = templateText.substr(start, end - start);
        }
    }
    return templateText;
}

/// Значения настраиваемых свойств из текста описателя; служебные заполнители
/// шаблона (UUID, имя, синоним, комментарий) в результат не попадают.  Ссылки
/// показываются путями объектов, а не UUID (ADR-0105).
void fillObjectProperties(const detail::ObjectKindEntry& entry, std::u16string_view text,
                          const ObjectReferenceScope& scope,
                          std::vector<std::pair<std::u16string, std::u16string>>* properties) {
    std::vector<CapturedObjectProperty> captured;
    if (!captureObjectProperties(text, propertyCaptureTemplate(entry), &captured, nullptr)) {
        return;
    }
    for (CapturedObjectProperty& item : captured) {
        const detail::ObjectKindPropertyEntry* property = findKindProperty(entry, item.key);
        if (property == nullptr) {
            continue;
        }
        properties->emplace_back(std::move(item.key),
                                 referenceDisplayValue(*property, scope, item.value));
    }
}

/// Значение свойства: имя (`category=ActionsPanel`) заменяется числом платформы,
/// число принимается как есть, путь ссылки — UUID объекта, список путей — текст
/// списка в формате платформы.  Незнакомое имя — ошибка, иначе в описатель
/// попала бы строка, которую платформа не поймёт.
bool resolveObjectPropertyValue(const detail::ObjectKindPropertyEntry& property,
                                const ObjectReferenceScope& scope,
                                const std::u16string& rawValue, std::u16string* value,
                                std::u16string* error) {
    if (property.kind == ObjectPropertyKind::Reference) {
        return resolveReferencePath(property, scope, rawValue, value, error);
    }
    if (property.kind == ObjectPropertyKind::ReferenceList) {
        std::vector<std::u16string> uuids;
        for (const std::u16string& item : splitReferenceList(rawValue)) {
            std::u16string uuid;
            if (!resolveReferencePath(property, scope, item, &uuid, error)) {
                return false;
            }
            uuids.push_back(std::move(uuid));
        }
        return renderReferenceList(uuids, property.itemTemplate, value, error);
    }
    if (property.kind == ObjectPropertyKind::TypeList) {
        return resolveTypeSetValue(property, scope, rawValue, value, error);
    }
    const std::u16string trimmed = v8::base::trim(rawValue);
    if (trimmed.empty()) {
        // Пустое текстовое значение допустимо: необязательное свойство можно
        // очистить, а обязательное отсеет проверка обязательных свойств.
        if (property.kind == ObjectPropertyKind::Text) {
            value->clear();
            return true;
        }
        setError(error, u"Пустое значение свойства «" + std::u16string(property.title) + u"»");
        return false;
    }
    // Текстовое свойство подставляется в описатель между кавычками шаблона:
    // кавычка в значении сломала бы строку, а перевод строки — раскладку.
    if (property.kind == ObjectPropertyKind::Text &&
        (trimmed.find(u'"') != std::u16string::npos ||
         trimmed.find(u'\n') != std::u16string::npos ||
         trimmed.find(u'\r') != std::u16string::npos)) {
        setError(error, u"Недопустимое значение свойства «" + std::u16string(property.title) +
                            u"»: кавычки и переводы строк не поддерживаются");
        return false;
    }
    for (const detail::ObjectKindPropertyValueEntry& candidate : property.values) {
        if (v8::base::equalsIgnoreCase(candidate.name, trimmed)) {
            *value = candidate.number;
            return true;
        }
    }
    bool allDigits = true;
    for (const char16_t ch : trimmed) {
        if (!isDigit16(ch)) {
            allDigits = false;
            break;
        }
    }
    if (allDigits) {
        *value = trimmed;
        return true;
    }
    if (!property.values.empty()) {
        std::u16string names;
        for (const detail::ObjectKindPropertyValueEntry& candidate : property.values) {
            if (!names.empty()) {
                names += u", ";
            }
            names += candidate.name;
        }
        setError(error, u"Недопустимое значение свойства «" + std::u16string(property.title) +
                            u"»: «" + trimmed + u"». Допустимые значения: " + names +
                            u" (или число платформы)");
        return false;
    }
    *value = trimmed;
    return true;
}

/// Текст нового описателя: шаблон вида с UUID, именем, синонимом, комментарием
/// и значениями по умолчанию; переданные свойства перекрывают умолчания.
/// Обязательные свойства проверяются здесь: платформа не грузит объект без них
/// (ADR-0105), поэтому незаполненный описатель не пишется.
std::optional<std::u16string> renderObjectText(
    const detail::ObjectKindEntry& entry, const ObjectReferenceScope& scope,
    const std::u16string& uuid, const std::u16string& name, const std::u16string& synonym,
    const std::u16string& comment,
    const std::vector<std::pair<std::u16string, std::u16string>>& properties,
    std::u16string* error) {
    std::vector<std::pair<std::u16string, std::u16string>> values;
    values.emplace_back(u"UUID", uuid);
    values.emplace_back(u"NAME", quoteString(name));
    // Сырое имя без кавычек: из него строятся значения по умолчанию вида
    // (`файл публикации` web-сервиса, ADR-0110).
    values.emplace_back(u"RAWNAME", name);
    values.emplace_back(u"SYNONYM", localizedList(synonym));
    values.emplace_back(u"COMMENT", quoteString(comment));
    for (const detail::ObjectKindPropertyEntry& property : entry.properties) {
        std::u16string defaultValue = property.defaultValue;
        if (defaultValue.empty() && property.autoValue != nullptr) {
            defaultValue = property.autoValue;
        }
        // Значение по умолчанию может ссылаться на уже вычисленные заполнители
        // (`@RAWNAME@.1cws`); ссылки вперёд не поддерживаются.
        if (defaultValue.find(u'@') != std::u16string::npos) {
            std::u16string expanded;
            if (!applyObjectPlaceholders(defaultValue, values, &expanded, error)) {
                return std::nullopt;
            }
            defaultValue = std::move(expanded);
        }
        values.emplace_back(property.key, std::move(defaultValue));
    }
    appendDefaultPlaceholders(entry.defaults, &values);
    appendGeneratedPlaceholders(entry.generated, &values);
    for (const auto& [rawKey, rawValue] : properties) {
        const detail::ObjectKindPropertyEntry* property = findKindProperty(entry, rawKey);
        if (property == nullptr) {
            setError(error, u"У вида «" + std::u16string(entry.title) + u"» нет свойства «" +
                                v8::base::trim(rawKey) + u"»");
            return std::nullopt;
        }
        std::u16string value;
        if (!resolveObjectPropertyValue(*property, scope, rawValue, &value, error)) {
            return std::nullopt;
        }
        // Пустое значение свойства с автоматическим умолчанием (файл
        // публикации web-сервиса) заполняется по имени объекта.
        if (property->autoValue != nullptr && v8::base::trim(value).empty()) {
            std::u16string expanded;
            if (!applyObjectPlaceholders(property->autoValue, values, &expanded, error)) {
                return std::nullopt;
            }
            value = std::move(expanded);
        }
        auto found = std::find_if(values.begin(), values.end(), [&](const auto& pair) {
            return v8::base::equalsIgnoreCase(pair.first, property->key);
        });
        if (found == values.end()) {
            setError(error, u"Шаблон вида «" + std::u16string(entry.title) +
                                u"» не содержит свойства «" + std::u16string(property->key) + u"»");
            return std::nullopt;
        }
        found->second = value;
    }
    for (const detail::ObjectKindPropertyEntry& property : entry.properties) {
        if (!property.required) {
            continue;
        }
        const auto found = std::find_if(values.begin(), values.end(), [&](const auto& pair) {
            return v8::base::equalsIgnoreCase(pair.first, property.key);
        });
        if (found == values.end() || !objectPropertyValueMissing(property, found->second)) {
            continue;
        }
        if (property.kind == ObjectPropertyKind::ReferenceList) {
            setError(error, u"У вида «" + std::u16string(entry.title) +
                                u"» не заполнено свойство «" + std::u16string(property.title) +
                                u"»: укажите хотя бы один путь объекта, "
                                u"например Catalog.Организации");
        } else if (property.kind == ObjectPropertyKind::TypeList) {
            setError(error, u"У вида «" + std::u16string(entry.title) +
                                u"» не заполнено свойство «" + std::u16string(property.title) +
                                u"»: укажите хотя бы один тип объекта, "
                                u"например Catalog.Организации");
        } else if (property.kind == ObjectPropertyKind::Text) {
            setError(error, u"У вида «" + std::u16string(entry.title) +
                                u"» не заполнено свойство «" + std::u16string(property.title) +
                                u"»: укажите значение свойства");
        } else {
            const std::vector<std::u16string> allowed = referenceKindIds(property.referenceKinds);
            std::u16string hint = u"укажите путь объекта — вид и имя через точку";
            if (allowed.empty()) {
                hint += u" (например, Catalog.Организации)";
            } else {
                hint += u"; допустимые виды: ";
                for (std::size_t i = 0; i < allowed.size(); ++i) {
                    if (i > 0) {
                        hint += u", ";
                    }
                    hint += allowed[i];
                }
            }
            setError(error, u"У вида «" + std::u16string(entry.title) +
                                u"» не заполнено свойство «" + std::u16string(property.title) +
                                u"»: " + hint);
        }
        return std::nullopt;
    }
    // Блок типов стандартных реквизитов регистра накопления зависит от вида
    // регистра (у остатков пять реквизитов, у оборотов четыре), поэтому он
    // собирается при записи, а не хранится в шаблоне (ADR-0119).
    if (std::u16string_view(entry.id) == u"AccumulationRegister") {
        bool turnovers = false;
        for (const auto& [key, value] : values) {
            if (v8::base::equalsIgnoreCase(key, u"REGISTERTYPE")) {
                turnovers = v8::base::trim(value) == u"1";
                break;
            }
        }
        values.emplace_back(u"STANDARDATTRIBUTES", accumulationStandardAttributes(turnovers));
    }
    // Блок типов стандартных реквизитов плана счетов одинаков для всех планов:
    // он собирается из шаблона и карт типов при записи (ADR-0120).
    if (std::u16string_view(entry.id) == u"ChartOfAccounts") {
        values.emplace_back(u"STANDARDATTRIBUTES", chartOfAccountsStandardAttributes());
    }
    // Блок типов стандартных реквизитов плана видов характеристик один для всех
    // планов: он собирается из частей при записи (ADR-0123).
    if (std::u16string_view(entry.id) == u"ChartOfCharacteristicTypes") {
        values.emplace_back(u"STANDARDATTRIBUTES",
                            chartOfCharacteristicTypesStandardAttributes());
    }
    // Регистр бухгалтерии: версия заголовка зависит от длины корректировки
    // периода, а блок стандартных реквизитов — от корреспонденции (ADR-0121).
    if (std::u16string_view(entry.id) == u"AccountingRegister") {
        std::u16string adjustment = u"1";
        std::u16string correspondence = u"0";
        for (const auto& [key, value] : values) {
            if (v8::base::equalsIgnoreCase(key, u"PERIODADJUSTMENT")) {
                adjustment = v8::base::trim(value);
            } else if (v8::base::equalsIgnoreCase(key, u"CORRESPONDENCE")) {
                correspondence = v8::base::trim(value);
            }
        }
        bool digitsOnly = !adjustment.empty();
        for (const char16_t ch : adjustment) {
            if (!isDigit16(ch)) {
                digitsOnly = false;
                break;
            }
        }
        if (!digitsOnly) {
            setError(error, u"Длина корректировки периода регистра бухгалтерии задаётся "
                            u"неотрицательным числом");
            return std::nullopt;
        }
        const bool zeroAdjustment = adjustment == u"0";
        values.emplace_back(u"VERSIONPREFIX", zeroAdjustment ? u"{21," : u"{22,22,");
        values.emplace_back(u"STANDARDATTRIBUTES",
                            accountingStandardAttributes(correspondence == u"1"));
    }
    std::u16string text;
    if (!applyObjectPlaceholders(entry.templateText, values, &text, error)) {
        return std::nullopt;
    }
    return text;
}

/// Объект по имени (или по UUID): UUID, текст описателя и его поля.
bool findObjectByName(const std::vector<FileRow>& rows, std::u16string_view configText,
                      const detail::ObjectKindEntry& entry, std::u16string_view name,
                      std::u16string* uuid, ObjectHeader* header, std::u16string* text,
                      std::u16string* error) {
    std::u16string listError;
    const std::vector<std::u16string> uuids =
        classListUuids(configText, entry.collectionUuid, &listError);
    if (!listError.empty()) {
        setError(error, listError);
        return false;
    }
    const std::u16string wanted = v8::base::trim(name);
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
    setError(error, u"«" + std::u16string(entry.title) + u" «" + wanted + u"» не найден в конфигурации");
    return false;
}

/// Занято ли имя другим объектом того же вида (без учёта регистра).
bool objectNameTaken(const std::vector<FileRow>& rows, std::u16string_view configText,
                     const detail::ObjectKindEntry& entry, std::u16string_view name,
                     std::u16string_view skipUuid) {
    std::u16string listError;
    const std::vector<std::u16string> uuids =
        classListUuids(configText, entry.collectionUuid, &listError);
    if (!listError.empty()) {
        return false;
    }
    for (const std::u16string& candidate : uuids) {
        if (!skipUuid.empty() && v8::base::equalsIgnoreCase(candidate, skipUuid)) {
            continue;
        }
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
            return true;
        }
    }
    return false;
}

/// Применяет неприменённую конфигурацию, поднимает первую конфигурацию пустой
/// базы и отдаёт строки `CONFIG`, текст корня и файл `versions` — то же
/// состояние, с которым работают остальные писатели.
bool loadWorkingConfiguration(DatabaseEditor& editor, std::vector<FileRow>* rows,
                              std::u16string* configText, const FileRow** configRow,
                              bool* configurationCreated, std::size_t* cachesReset,
                              std::u16string* error) {
    if (!applyPendingConfigurationIfAny(editor, error)) {
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    if (!readFileRows(*table, *rows, error)) {
        return false;
    }
    bool created = false;
    std::size_t caches = 0;
    if (findFile(*rows, kRootFile) == nullptr) {
        if (!ensureConfiguration(editor, &created, &caches, error)) {
            return false;
        }
        table = editor.findTable(kConfigTable);
        if (table == nullptr || !readFileRows(*table, *rows, error)) {
            return false;
        }
    }
    if (!loadConfigRowText(*rows, configText, configRow, error)) {
        return false;
    }
    if (configurationCreated != nullptr) {
        *configurationCreated = created;
    }
    if (cachesReset != nullptr) {
        *cachesReset = caches;
    }
    return true;
}

/// Имена файлов объекта: сам описатель `<uuid>` и его части `<uuid>.<n>`
/// (модули, расписание, тела форм и макетов).
std::vector<std::u16string> objectFileNames(const std::vector<FileRow>& rows,
                                            std::u16string_view uuid) {
    std::vector<std::u16string> names;
    const std::u16string prefix = std::u16string(uuid) + u".";
    for (const FileRow& row : rows) {
        if (row.name == uuid || row.name.rfind(prefix, 0) == 0) {
            names.push_back(row.name);
        }
    }
    return names;
}

const FileRow* findRowData(const std::vector<FileRow>& rows, std::u16string_view name) {
    return findFile(rows, name);
}

/// Строка `versions`, которую надо переписать после правки файлов; без неё
/// платформа не увидит изменений.
bool readVersionsRow(const std::vector<FileRow>& rows, const FileRow** row,
                     std::u16string* text, std::u16string* error) {
    const FileRow* found = findFile(rows, kVersionsFile);
    if (found == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> decoded = decodePayload(found->stored, error);
    if (!decoded.has_value()) {
        return false;
    }
    if (row != nullptr) {
        *row = found;
    }
    *text = *decoded;
    return true;
}

/// Алфавит base64 платформы — обычный RFC 4648 (ADR-0109).
constexpr char16_t kBase64Alphabet[] =
    u"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/// Base64 без переносов: тело картинки и двоичного макета лежит так.
std::u16string encodeBase64(std::span<const std::uint8_t> bytes) {
    std::u16string result;
    result.reserve((bytes.size() + 2) / 3 * 4);
    std::size_t index = 0;
    while (index + 3 <= bytes.size()) {
        const std::uint32_t block = (static_cast<std::uint32_t>(bytes[index]) << 16) |
                                    (static_cast<std::uint32_t>(bytes[index + 1]) << 8) |
                                    static_cast<std::uint32_t>(bytes[index + 2]);
        result += kBase64Alphabet[(block >> 18) & 0x3Fu];
        result += kBase64Alphabet[(block >> 12) & 0x3Fu];
        result += kBase64Alphabet[(block >> 6) & 0x3Fu];
        result += kBase64Alphabet[block & 0x3Fu];
        index += 3;
    }
    const std::size_t rest = bytes.size() - index;
    if (rest == 1) {
        const std::uint32_t block = static_cast<std::uint32_t>(bytes[index]) << 16;
        result += kBase64Alphabet[(block >> 18) & 0x3Fu];
        result += kBase64Alphabet[(block >> 12) & 0x3Fu];
        result += u"==";
    } else if (rest == 2) {
        const std::uint32_t block = (static_cast<std::uint32_t>(bytes[index]) << 16) |
                                    (static_cast<std::uint32_t>(bytes[index + 1]) << 8);
        result += kBase64Alphabet[(block >> 18) & 0x3Fu];
        result += kBase64Alphabet[(block >> 12) & 0x3Fu];
        result += kBase64Alphabet[(block >> 6) & 0x3Fu];
        result += u'=';
    }
    return result;
}

/// Тело base64 в раскладке платформы: строки по 64 символа, разделитель
/// `\r\r\n`.  Платформа пишет переводы строк payload как `\r\n` поверх тела,
/// которое уже хранит `\r\n` на каждой строке, поэтому в замеренном payload
/// (ADR-0109) видно удвоенный `\r`; при чтении любые пробельные символы
/// пропускаются.
std::u16string platformBase64Body(std::span<const std::uint8_t> bytes) {
    const std::u16string plain = encodeBase64(bytes);
    std::u16string body;
    body.reserve(plain.size() + plain.size() / 64 * 2);
    for (std::size_t index = 0; index < plain.size(); index += 64) {
        if (index != 0) {
            body += u"\r\r\n";
        }
        body.append(plain, index, std::min<std::size_t>(64, plain.size() - index));
    }
    return body;
}

int base64Value16(char16_t ch) {
    if (ch >= u'A' && ch <= u'Z') {
        return static_cast<int>(ch - u'A');
    }
    if (ch >= u'a' && ch <= u'z') {
        return static_cast<int>(ch - u'a') + 26;
    }
    if (ch >= u'0' && ch <= u'9') {
        return static_cast<int>(ch - u'0') + 52;
    }
    if (ch == u'+') {
        return 62;
    }
    if (ch == u'/') {
        return 63;
    }
    return -1;
}

/// Декодирует тело base64: `=` завершает данные, переводы строк и пробелы
/// пропускаются, посторонний символ — ошибка (payload платформы, а не файл
/// пользователя, поэтому мусор лучше заметить).
bool decodePlatformBase64(std::u16string_view body, std::vector<std::uint8_t>* bytes,
                          std::u16string* error) {
    std::vector<std::uint8_t> result;
    result.reserve(body.size() * 3 / 4 + 1);
    std::uint32_t buffer = 0;
    int bits = 0;
    for (const char16_t ch : body) {
        if (ch == u'=') {
            break;
        }
        const int value = base64Value16(ch);
        if (value < 0) {
            if (ch == u' ' || ch == u'\t' || ch == u'\r' || ch == u'\n') {
                continue;
            }
            setError(error, u"В base64-теле payload недопустимый символ");
            return false;
        }
        buffer = (buffer << 6) | static_cast<std::uint32_t>(value);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            result.push_back(static_cast<std::uint8_t>((buffer >> bits) & 0xFFu));
        }
    }
    *bytes = std::move(result);
    return true;
}

/// Тело base64 из payload: границы данных внутри `{#base64:…}`; пусто —
/// обёртки нет.
std::optional<std::u16string_view> base64BodyOf(std::u16string_view text) {
    const std::size_t open = text.find(u"{#base64:");
    if (open == std::u16string_view::npos) {
        return std::nullopt;
    }
    const std::size_t start = open + std::size_t{9};
    const std::size_t close = text.find(u'}', start);
    if (close == std::u16string_view::npos) {
        return std::nullopt;
    }
    return text.substr(start, close - start);
}

/// Флаг `LoadTransparent` из заголовка payload картинки
/// `{1,{<флаг>,0,-1,-1},…}`; если заголовка нет — прозрачности нет.
void pictureTransparency(std::u16string_view text, bool* transparent) {
    *transparent = false;
    std::size_t pos = 0;
    const auto skipSpace = [&text, &pos] {
        while (pos < text.size() && (text[pos] == u' ' || text[pos] == u'\t' ||
                                     text[pos] == u'\r' || text[pos] == u'\n')) {
            ++pos;
        }
    };
    // `{1,` — версия обёртки, затем `{<флаг>,…}` — заголовок картинки.
    skipSpace();
    if (pos >= text.size() || text[pos] != u'{') {
        return;
    }
    ++pos;
    skipSpace();
    while (pos < text.size() && isDigit16(text[pos])) {
        ++pos;
    }
    skipSpace();
    if (pos >= text.size() || text[pos] != u',') {
        return;
    }
    ++pos;
    skipSpace();
    if (pos >= text.size() || text[pos] != u'{') {
        return;
    }
    ++pos;
    skipSpace();
    *transparent = pos < text.size() && text[pos] == u'1';
}

/// Текст payload картинки: `{1,{<прозрачность>,0,-1,-1},{{#base64:…}}}`.
std::u16string renderPicturePayload(std::span<const std::uint8_t> bytes, bool transparent) {
    std::u16string text = u"{1,\r\n{";
    text += transparent ? u'1' : u'0';
    text += u",0,-1,-1},\r\n{\r\n{#base64:";
    text += platformBase64Body(bytes);
    text += u"}\r\n}\r\n}";
    return text;
}

/// Текст payload двоичного макета: `{1,{#base64:…}}`.
std::u16string renderBinaryPayload(std::span<const std::uint8_t> bytes) {
    std::u16string text = u"{1,\r\n{#base64:";
    text += platformBase64Body(bytes);
    text += u"}\r\n}";
    return text;
}

/// Читает payload картинки: прозрачность из заголовка и байты файла.
bool parsePicturePayload(std::u16string_view text, bool* transparent,
                         std::vector<std::uint8_t>* bytes, std::u16string* error) {
    const std::optional<std::u16string_view> body = base64BodyOf(text);
    if (!body.has_value()) {
        setError(error, u"Payload картинки без base64-обёртки");
        return false;
    }
    pictureTransparency(text, transparent);
    return decodePlatformBase64(*body, bytes, error);
}

/// Читает payload двоичного макета: байты из base64-обёртки.
bool parseBinaryPayload(std::u16string_view text, std::vector<std::uint8_t>* bytes,
                        std::u16string* error) {
    const std::optional<std::u16string_view> body = base64BodyOf(text);
    if (!body.has_value()) {
        setError(error, u"Payload двоичного макета без base64-обёртки");
        return false;
    }
    return decodePlatformBase64(*body, bytes, error);
}

/// Раскладка payload объекта: у макета её выбирает свойство `TYPE` (base64
/// только у двоичных данных), у остальных видов она одна (ADR-0109).
bool payloadBase64Layout(const detail::ObjectKindEntry& entry,
                         const detail::ObjectKindPayloadEntry& payload,
                         std::u16string_view descriptorText, bool* base64,
                         std::u16string* error) {
    *base64 = true;
    if (payload.switchProperty == nullptr || payload.switchProperty[0] == u'\0') {
        return true;
    }
    std::vector<CapturedObjectProperty> captured;
    std::u16string captureError;
    if (!captureObjectProperties(descriptorText, entry.templateText, &captured, &captureError)) {
        setError(error, u"Не удалось прочитать свойство «" +
                            std::u16string(payload.switchProperty) + u"» описателя: " +
                            captureError);
        return false;
    }
    for (const CapturedObjectProperty& item : captured) {
        if (v8::base::equalsIgnoreCase(item.key, payload.switchProperty)) {
            *base64 = v8::base::trim(item.value) == payload.base64Value;
            return true;
        }
    }
    setError(error, u"В описателе объекта нет свойства «" +
                        std::u16string(payload.switchProperty) +
                        u"», от которого зависит раскладка payload");
    return false;
}

/// Находит объект и его payload-файл для чтения: вид и суффикс проверяются по
/// реестру, описатель читается целиком — он нужен раскладке макета.  Отсутствие
/// файла — не ошибка: `*present` остаётся `false`.
bool findObjectPayloadFile(const std::filesystem::path& databasePath,
                           std::u16string_view kind, std::u16string_view name,
                           std::u16string_view suffix,
                           const detail::ObjectKindEntry** entryOut,
                           const detail::ObjectKindPayloadEntry** payloadOut,
                           std::u16string* descriptorText, bool* present,
                           std::vector<std::uint8_t>* stored, std::u16string* error) {
    *entryOut = nullptr;
    *payloadOut = nullptr;
    *present = false;
    const detail::ObjectKindEntry* entry = findObjectKindEntry(kind);
    if (entry == nullptr) {
        setError(error, unknownObjectKindMessage(kind));
        return false;
    }
    const detail::ObjectKindPayloadEntry* payload = findKindPayload(*entry, suffix);
    if (payload == nullptr) {
        setError(error, unknownPayloadMessage(*entry, suffix));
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
    std::u16string uuid;
    ObjectHeader header;
    if (!findObjectByName(rows, configText, *entry, name, &uuid, &header, nullptr, error)) {
        return false;
    }
    const FileRow* descriptorRow = findFile(rows, uuid);
    if (descriptorRow == nullptr) {
        setError(error, u"В конфигурации нет описателя объекта «" + v8::base::trim(name) + u"»");
        return false;
    }
    const std::optional<std::u16string> descriptor = decodePayload(descriptorRow->stored, error);
    if (!descriptor.has_value()) {
        return false;
    }
    *descriptorText = *descriptor;
    *entryOut = entry;
    *payloadOut = payload;
    const FileRow* row = findFile(rows, uuid + u"." + payload->suffix);
    if (row == nullptr) {
        return true;
    }
    const std::optional<std::vector<std::uint8_t>> inflated =
        v8::storage::inflateRaw(row->stored, v8::storage::kDefaultInflateLimit, error);
    if (!inflated.has_value()) {
        return false;
    }
    *stored = std::move(*inflated);
    *present = true;
    return true;
}

/// True, когда payload вида хранится байтами, а не текстом (ADR-0109).
bool payloadIsBinary(const detail::ObjectKindPayloadEntry& payload) {
    return payload.kind == ObjectPayloadKind::Binary ||
           payload.kind == ObjectPayloadKind::Picture ||
           payload.kind == ObjectPayloadKind::Raw;
}

/// Коллекция значений вида в описателе (`{bee0a08c-…,N,…}`): её границы, число
/// элементов и границы счётчика (ADR-0112).  Раскладка та же, что у коллекции
/// реквизитов справочника, поэтому поиск общий.
bool findObjectValuesCollection(std::u16string_view text, std::u16string_view collectionUuid,
                                ValueSpan* list, std::uint32_t* count, ValueSpan* countSpan) {
    return findAttributeCollectionWith(text, collectionUuid, list, count, countSpan);
}

/// Одно значение по элементу `{{0,<общие поля значения>},0}`: UUID, имя, синоним
/// и комментарий стоят в том же порядке, что у описателя объекта
/// (`{1,0,<uuid>},"<имя>",<синоним>,"<комментарий>"`), поэтому поля читает
/// общий разбор заголовка (замер ADR-0112).
bool readObjectValue(std::u16string_view item, ObjectValueInfo* value, std::u16string* error) {
    constexpr std::size_t kUuidLength = 36;
    const std::size_t id = item.find(u"{1,0,");
    if (id == std::u16string_view::npos || id + 5 + kUuidLength + 1 > item.size()) {
        setError(error, u"В описателе нет полей значения перечисления");
        return false;
    }
    const std::u16string uuid(item.substr(id + 5, kUuidLength));
    if (!isBareGuidName(uuid) || item[id + 5 + kUuidLength] != u'}') {
        setError(error, u"В описателе значения перечисления нет UUID");
        return false;
    }
    ObjectHeader header;
    if (!locateObjectHeader(item, uuid, &header, error)) {
        return false;
    }
    value->uuid = uuid;
    value->name = std::move(header.name);
    value->synonym = std::move(header.synonym);
    value->comment = std::move(header.comment);
    return true;
}

/// Все значения коллекции в порядке описателя.
bool readObjectValues(std::u16string_view text, std::u16string_view collectionUuid,
                      std::vector<ObjectValueInfo>* values, std::u16string* error) {
    values->clear();
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findObjectValuesCollection(text, collectionUuid, &list, &count, &countSpan)) {
        setError(error, u"В описателе вида нет коллекции значений");
        return false;
    }
    std::size_t i = countSpan.end;
    for (std::uint32_t k = 0; k < count; ++k) {
        if (!skipComma(text, i)) {
            setError(error, u"Не удалось прочитать список значений перечисления");
            return false;
        }
        const std::optional<ValueSpan> item = nextValueSpan(text, i);
        if (!item.has_value()) {
            setError(error, u"Не удалось прочитать значение перечисления");
            return false;
        }
        ObjectValueInfo value;
        if (!readObjectValue(text.substr(item->start, item->end - item->start), &value, error)) {
            return false;
        }
        values->push_back(std::move(value));
    }
    return true;
}

/// Текст одного значения: ровно та раскладка, которую пишет платформа 8.3.27
/// (замер ADR-0112); меняются только UUID, имя, синоним и комментарий.
std::u16string buildObjectValueItem(const ObjectValueInfo& value) {
    std::u16string item = u"{\n{0,\n{3,\n{1,0,";
    item += value.uuid;
    item += u"},";
    item += quoteString(value.name);
    item += u",\n";
    item += localizedList(value.synonym);
    item += u",";
    item += quoteString(value.comment);
    item += u",0,0,00000000-0000-0000-0000-000000000000,0}\n},0}";
    return item;
}

/// Коллекция значений целиком: пустая — `{<коллекция>,0}`, непустая — по
/// элементу на значение (замер ADR-0112).
std::u16string renderObjectValues(std::u16string_view collectionUuid,
                                  const std::vector<ObjectValueInfo>& values) {
    std::u16string text =
        u"{" + std::u16string(collectionUuid) + u"," + numberText(values.size());
    if (values.empty()) {
        text += u'}';
        return text;
    }
    text += u",\n";
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i > 0) {
            text += u",\n";
        }
        text += buildObjectValueItem(values[i]);
    }
    text += u"\n}";
    return text;
}

/// Проверяет значения и заполняет пустые UUID: имена непустые, допустимые и
/// уникальные без учёта регистра, UUID — корректные и тоже уникальные.
bool prepareObjectValues(const std::vector<ObjectValueInfo>& values,
                         std::vector<ObjectValueInfo>* prepared, std::u16string* error) {
    prepared->clear();
    prepared->reserve(values.size());
    for (const ObjectValueInfo& raw : values) {
        ObjectValueInfo value;
        value.uuid = v8::base::trim(raw.uuid);
        value.name = v8::base::trim(raw.name);
        value.synonym = v8::base::trim(raw.synonym);
        value.comment = v8::base::trim(raw.comment);
        if (value.name.empty()) {
            setError(error, u"Не заполнено имя значения перечисления");
            return false;
        }
        if (!isValidObjectName(value.name)) {
            setError(error, u"Недопустимое имя значения перечисления: «" + value.name +
                                u"» (разрешены буквы, цифры и _, первым символом не цифра)");
            return false;
        }
        if (value.uuid.empty()) {
            value.uuid = v8::base::Guid::generate().toString();
        } else if (!isBareGuidName(value.uuid)) {
            setError(error, u"Некорректный UUID значения перечисления «" + value.name + u"»: «" +
                                value.uuid + u"»");
            return false;
        }
        for (const ObjectValueInfo& known : *prepared) {
            if (v8::base::equalsIgnoreCase(known.name, value.name)) {
                setError(error, u"Значение перечисления «" + value.name + u"» встречается дважды");
                return false;
            }
            if (v8::base::equalsIgnoreCase(known.uuid, value.uuid)) {
                setError(error, u"UUID значения перечисления «" + value.name +
                                    u"» совпадает с UUID значения «" + known.name + u"»");
                return false;
            }
        }
        prepared->push_back(std::move(value));
    }
    return true;
}

/// Заменяет коллекцию значений в описателе целиком; переводы строк — как в
/// описателе, чтобы запись платформы и наша не смешивали CRLF и LF.
bool replaceObjectValuesInText(std::u16string* text, std::u16string_view collectionUuid,
                               const std::vector<ObjectValueInfo>& values,
                               std::u16string* error) {
    std::vector<ObjectValueInfo> prepared;
    if (!prepareObjectValues(values, &prepared, error)) {
        return false;
    }
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findObjectValuesCollection(*text, collectionUuid, &list, &count, &countSpan)) {
        setError(error, u"В описателе вида нет коллекции значений");
        return false;
    }
    std::u16string rendered = renderObjectValues(collectionUuid, prepared);
    if (text->find(u"\r\n") != std::u16string::npos) {
        rendered = withCarriageReturns(rendered);
    }
    text->replace(list.start, list.end - list.start, rendered);
    return true;
}

} // namespace

const std::vector<ObjectKindInfo>& objectKinds() {
    static const std::vector<ObjectKindInfo> kinds = [] {
        std::vector<ObjectKindInfo> result;
        for (const detail::ObjectKindEntry* entry : kObjectKindEntries) {
            ObjectKindInfo info;
            info.id = entry->id;
            info.title = entry->title;
            info.pluralTitle = entry->pluralTitle;
            info.addActionTitle = entry->addActionTitle;
            info.editActionTitle = entry->editActionTitle;
            info.removeActionTitle = entry->removeActionTitle;
            info.collectionUuid = entry->collectionUuid;
            if (entry->valuesCollectionUuid != nullptr) {
                info.valuesCollectionUuid = entry->valuesCollectionUuid;
            }
            info.storage = entry->storage;
            info.createsTables = entry->createsTables;
            for (const detail::ObjectKindPayloadEntry& payload : entry->payloads) {
                ObjectPayloadInfo payloadInfo;
                payloadInfo.suffix = payload.suffix;
                payloadInfo.title = payload.title;
                payloadInfo.kind = payload.kind;
                info.payloads.push_back(std::move(payloadInfo));
            }
            result.push_back(std::move(info));
        }
        return result;
    }();
    return kinds;
}

const ObjectKindInfo* findObjectKind(std::u16string_view idOrTitle) {
    const std::u16string target = v8::base::trim(idOrTitle);
    for (const ObjectKindInfo& info : objectKinds()) {
        if (v8::base::equalsIgnoreCase(info.id, target) ||
            v8::base::equalsIgnoreCase(info.title, target) ||
            v8::base::equalsIgnoreCase(info.pluralTitle, target)) {
            return &info;
        }
    }
    return nullptr;
}

const ObjectKindInfo* findObjectKindByCollection(std::u16string_view collectionUuid) {
    const std::u16string target = v8::base::trim(collectionUuid);
    for (const ObjectKindInfo& info : objectKinds()) {
        if (v8::base::equalsIgnoreCase(info.collectionUuid, target)) {
            return &info;
        }
    }
    return nullptr;
}

std::vector<ObjectPropertyInfo> objectKindProperties(std::u16string_view idOrTitle) {
    std::vector<ObjectPropertyInfo> result;
    const detail::ObjectKindEntry* entry = findObjectKindEntry(idOrTitle);
    if (entry == nullptr) {
        return result;
    }
    for (const detail::ObjectKindPropertyEntry& property : entry->properties) {
        ObjectPropertyInfo info;
        info.key = property.key;
        info.title = property.title;
        info.defaultValue = property.defaultValue;
        info.kind = property.kind;
        info.required = property.required;
        info.referenceKinds = referenceKindIds(property.referenceKinds);
        for (const detail::ObjectKindPropertyValueEntry& value : property.values) {
            ObjectPropertyValue item;
            item.name = value.name;
            item.number = value.number;
            item.title = value.title;
            info.values.push_back(std::move(item));
        }
        result.push_back(std::move(info));
    }
    return result;
}

std::vector<ObjectPayloadInfo> objectKindPayloads(std::u16string_view idOrTitle) {
    std::vector<ObjectPayloadInfo> result;
    const detail::ObjectKindEntry* entry = findObjectKindEntry(idOrTitle);
    if (entry == nullptr) {
        return result;
    }
    for (const detail::ObjectKindPayloadEntry& payload : entry->payloads) {
        ObjectPayloadInfo info;
        info.suffix = payload.suffix;
        info.title = payload.title;
        info.kind = payload.kind;
        result.push_back(std::move(info));
    }
    return result;
}

bool objectKindHasValues(std::u16string_view idOrTitle) {
    const detail::ObjectKindEntry* entry = findObjectKindEntry(idOrTitle);
    return entry != nullptr && entry->valuesCollectionUuid != nullptr;
}

const std::vector<ObjectReferenceKindInfo>& objectReferenceKinds() {
    static const std::vector<ObjectReferenceKindInfo> kinds = [] {
        std::vector<ObjectReferenceKindInfo> result;
        for (const ReferenceKindEntry& entry : kReferenceKindEntries) {
            const cf::CategoryInfo* info = cf::category(entry.collectionUuid);
            ObjectReferenceKindInfo kind;
            kind.id = entry.id;
            kind.title = info != nullptr ? info->typeTitle : std::u16string();
            kind.collectionUuid = entry.collectionUuid;
            result.push_back(std::move(kind));
        }
        return result;
    }();
    return kinds;
}

std::u16string objectReferenceKindTitle(std::u16string_view idOrTitle) {
    const ReferenceKindEntry* entry = findReferenceKindByPrefix(idOrTitle);
    if (entry == nullptr) {
        return {};
    }
    const cf::CategoryInfo* info = cf::category(entry->collectionUuid);
    return info != nullptr ? info->typeTitle : std::u16string();
}

bool listObjects(const std::filesystem::path& databasePath, std::u16string_view kind,
                 std::vector<ObjectInfo>* objects, std::u16string* error) {
    if (objects == nullptr) {
        setError(error, u"Не передан список объектов");
        return false;
    }
    objects->clear();
    const detail::ObjectKindEntry* entry = findObjectKindEntry(kind);
    if (entry == nullptr) {
        setError(error, unknownObjectKindMessage(kind));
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
    std::u16string listError;
    const std::vector<std::u16string> uuids =
        classListUuids(configText, entry->collectionUuid, &listError);
    if (!listError.empty()) {
        setError(error, listError);
        return false;
    }
    const ObjectReferenceScope scope{&rows, &configText};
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
        if (!locateObjectHeader(*decoded, candidate, &header, nullptr)) {
            continue;
        }
        ObjectInfo info;
        info.uuid = candidate;
        info.kind = entry->id;
        info.name = std::move(header.name);
        info.synonym = std::move(header.synonym);
        info.comment = std::move(header.comment);
        fillObjectProperties(*entry, *decoded, scope, &info.properties);
        objects->push_back(std::move(info));
    }
    std::sort(objects->begin(), objects->end(),
              [](const ObjectInfo& lhs, const ObjectInfo& rhs) { return lhs.name < rhs.name; });
    return true;
}

bool readObject(const std::filesystem::path& databasePath, std::u16string_view kind,
                std::u16string_view name, ObjectInfo* info, std::u16string* error,
                std::u16string* rawText) {
    if (info == nullptr) {
        setError(error, u"Не передана карточка объекта");
        return false;
    }
    const detail::ObjectKindEntry* entry = findObjectKindEntry(kind);
    if (entry == nullptr) {
        setError(error, unknownObjectKindMessage(kind));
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
    std::u16string uuid;
    ObjectHeader header;
    std::u16string text;
    if (!findObjectByName(rows, configText, *entry, name, &uuid, &header, &text, error)) {
        return false;
    }
    info->uuid = uuid;
    info->kind = entry->id;
    info->name = std::move(header.name);
    info->synonym = std::move(header.synonym);
    info->comment = std::move(header.comment);
    const ObjectReferenceScope scope{&rows, &configText};
    fillObjectProperties(*entry, text, scope, &info->properties);
    if (std::u16string_view(entry->id) == u"InformationRegister") {
        parseInformationRegisterFields(text, &info->fields, nullptr);
    } else if (std::u16string_view(entry->id) == u"AccumulationRegister") {
        parseAccumulationRegisterFields(text, &info->fields, nullptr);
    } else if (std::u16string_view(entry->id) == u"AccountingRegister") {
        parseAccountingRegisterFields(text, &info->fields, nullptr);
        // Длина корректировки периода лежит в конце заголовка, за блоком
        // стандартных реквизитов, поэтому в захват свойств не попадает.
        AccountingRegisterSettings settings;
        if (parseAccountingRegisterSettings(text, &settings, nullptr)) {
            info->properties.emplace_back(u"PERIODADJUSTMENT",
                                          numberText(settings.periodAdjustmentLength));
        }
    }
    if (rawText != nullptr) {
        *rawText = std::move(text);
    }
    return true;
}

/// Целое свойство вида в допустимых границах — длина кода или наименования
/// плана видов характеристик (ADR-0123).  Платформа принимает и большие
/// значения (замер: 60 и 200), движок ограничивает длину 1…255, чтобы запись
/// таблицы не превысила возможности 1CD.
bool parseChartOfCharacteristicTypesLength(const detail::ObjectKindPropertyEntry& property,
                                           std::u16string_view raw, std::uint32_t* value,
                                           std::u16string* error) {
    const std::u16string trimmed = v8::base::trim(std::u16string(raw));
    std::uint32_t parsed = 0;
    bool digits = !trimmed.empty();
    for (const char16_t ch : trimmed) {
        if (!isDigit16(ch)) {
            digits = false;
            break;
        }
        parsed = parsed * 10 + static_cast<std::uint32_t>(ch - u'0');
        if (parsed > 255) {
            break;
        }
    }
    if (!digits || parsed < 1 || parsed > 255) {
        setError(error, u"Свойство «" + std::u16string(property.title) +
                            u"» плана видов характеристик задаётся целым числом от 1 до 255");
        return false;
    }
    *value = parsed;
    return true;
}

/// Параметры таблицы плана видов характеристик из свойств черновика: длины
/// кода и наименования (по умолчанию 9 и 25) и признак иерархии.
bool chartOfCharacteristicTypesTableOptions(const detail::ObjectKindEntry& entry,
                                            const ObjectDraft& draft,
                                            std::uint32_t* codeLength,
                                            std::uint32_t* descriptionLength, bool* hierarchical,
                                            std::u16string* error) {
    *codeLength = 9;
    *descriptionLength = 25;
    *hierarchical = false;
    for (const auto& [rawKey, rawValue] : draft.properties) {
        const detail::ObjectKindPropertyEntry* property = findKindProperty(entry, rawKey);
        if (property == nullptr) {
            continue;
        }
        if (v8::base::equalsIgnoreCase(property->key, u"CODELENGTH")) {
            if (!parseChartOfCharacteristicTypesLength(*property, rawValue, codeLength, error)) {
                return false;
            }
        } else if (v8::base::equalsIgnoreCase(property->key, u"DESCRIPTIONLENGTH")) {
            if (!parseChartOfCharacteristicTypesLength(*property, rawValue, descriptionLength,
                                                       error)) {
                return false;
            }
        } else if (v8::base::equalsIgnoreCase(property->key, u"HIERARCHICAL")) {
            const std::u16string value = v8::base::trim(rawValue);
            bool chosen = !value.empty() && value != u"0";
            for (const detail::ObjectKindPropertyValueEntry& candidate : property->values) {
                if (v8::base::equalsIgnoreCase(candidate.name, value) ||
                    v8::base::trim(candidate.number) == value) {
                    chosen = v8::base::trim(candidate.number) == u"1";
                    break;
                }
            }
            *hierarchical = chosen;
        }
    }
    return true;
}

/// Creates the physical table of a kind that needs one (ADR-0113).  The
/// document, document journal, information register and accumulation register
/// tables are created here; other `createsTables` kinds are not written by the
/// engine yet.
bool createObjectTable(DatabaseEditor& editor, const detail::ObjectKindEntry& entry,
                       const ObjectDraft& draft, const std::u16string& recorderUuid,
                       const std::u16string& uuid, std::uint32_t* tableNumber,
                       std::u16string* error) {
    if (std::u16string_view(entry.id) == u"Document") {
        return createDocumentTable(editor, uuid, tableNumber, error);
    }
    if (std::u16string_view(entry.id) == u"DocumentJournal") {
        return createDocumentJournalTable(editor, uuid, tableNumber, error);
    }
    if (std::u16string_view(entry.id) == u"InformationRegister") {
        // Периодичность — число платформы из свойства `PERIODICITY`; основной
        // отбор по периоду на таблицу не влияет.
        bool periodic = false;
        for (const auto& [key, value] : draft.properties) {
            if (v8::base::equalsIgnoreCase(key, u"PERIODICITY")) {
                periodic = v8::base::trim(value) != u"0" && !v8::base::trim(value).empty();
            }
        }
        return createInformationRegisterTable(editor, uuid, draft.fields, periodic, tableNumber,
                                              error);
    }
    if (std::u16string_view(entry.id) == u"AccumulationRegister") {
        AccumulationRegisterKind kind = AccumulationRegisterKind::Balance;
        for (const auto& [property, value] : draft.properties) {
            if (v8::base::equalsIgnoreCase(property, u"REGISTERTYPE")) {
                const std::u16string number = v8::base::trim(value);
                kind = (number == u"1" || v8::base::equalsIgnoreCase(number, u"Turnovers"))
                           ? AccumulationRegisterKind::Turnovers
                           : AccumulationRegisterKind::Balance;
            }
        }
        return createAccumulationRegisterTables(editor, uuid, draft.fields, kind, recorderUuid,
                                                tableNumber, error);
    }
    if (std::u16string_view(entry.id) == u"ChartOfAccounts") {
        return createChartOfAccountsTable(editor, uuid, tableNumber, error);
    }
    if (std::u16string_view(entry.id) == u"ChartOfCharacteristicTypes") {
        // Длины кода и наименования и признак иерархии задаются при создании:
        // они определяют поля таблицы (ADR-0123).
        std::uint32_t codeLength = 9;
        std::uint32_t descriptionLength = 25;
        bool hierarchical = false;
        if (!chartOfCharacteristicTypesTableOptions(entry, draft, &codeLength,
                                                    &descriptionLength, &hierarchical, error)) {
            return false;
        }
        return createChartOfCharacteristicTypesTable(editor, uuid, codeLength,
                                                     descriptionLength, hierarchical,
                                                     tableNumber, error);
    }
    setError(error, u"Вид «" + std::u16string(entry.title) +
                        u"» создаёт таблицы, но движок пока не умеет их создавать");
    return false;
}

bool addObject(DatabaseEditor& editor, const ObjectDraft& draft, ObjectResult* result,
               std::u16string* error) {
    const detail::ObjectKindEntry* entry = findObjectKindEntry(draft.kind);
    if (entry == nullptr) {
        setError(error, unknownObjectKindMessage(draft.kind));
        return false;
    }
    if (entry->storage == ObjectKindStorage::Staged) {
        setError(error, u"Вид «" + std::u16string(entry->title) +
                            u"» создаёт таблицы и пишется в неприменённую конфигурацию — "
                            u"эта ветка движка ещё не реализована");
        return false;
    }
    const std::u16string name = v8::base::trim(draft.name);
    if (!isValidObjectName(name)) {
        setError(error, invalidNameMessage(name));
        return false;
    }
    std::vector<FileRow> rows;
    std::u16string configText;
    const FileRow* configRow = nullptr;
    bool configurationCreated = false;
    std::size_t cachesReset = 0;
    if (!loadWorkingConfiguration(editor, &rows, &configText, &configRow,
                                  &configurationCreated, &cachesReset, error)) {
        return false;
    }
    if (objectNameTaken(rows, configText, *entry, name, {})) {
        setError(error, u"«" + std::u16string(entry->title) + u" «" + name +
                            u"» уже есть в конфигурации");
        return false;
    }
    std::u16string uuid = v8::base::trim(draft.uuid);
    if (uuid.empty()) {
        uuid = v8::base::Guid::generate().toString();
    } else if (!isBareGuidName(uuid)) {
        setError(error, u"Некорректный UUID объекта: «" + uuid + u"»");
        return false;
    }
    // Поля регистров разрешаются до записи описателя: ссылка цели ищется в
    // той же конфигурации, что и объект (ADR-0118, ADR-0119).
    ObjectDraft prepared = draft;
    const bool informationRegister = std::u16string_view(entry->id) == u"InformationRegister";
    const bool accumulationRegister =
        std::u16string_view(entry->id) == u"AccumulationRegister";
    const bool accountingRegister =
        std::u16string_view(entry->id) == u"AccountingRegister";
    const auto prepareRegisterFields = [&](std::vector<InformationRegisterFieldDraft>& fields,
                                           bool* hasDimension, bool* hasResource) {
        *hasDimension = false;
        *hasResource = false;
        for (InformationRegisterFieldDraft& field : fields) {
            if (field.kind == InformationRegisterFieldKind::Dimension) {
                *hasDimension = true;
            } else {
                *hasResource = true;
            }
            field.name = v8::base::trim(field.name);
            if (!isValidObjectName(field.name)) {
                setError(error, u"Недопустимое имя поля регистра: «" + field.name + u"»");
                return false;
            }
            if (field.uuid.empty()) {
                field.uuid = v8::base::Guid::generate().toString();
            }
            if (field.attributeKind != AttributeKind::Reference) {
                continue;
            }
            AttributeResult resolved;
            resolved.kind = field.attributeKind;
            std::vector<std::u16string> targets{field.referenceName};
            if (!resolveDocumentReferenceTargets(rows, targets, &resolved, error)) {
                return false;
            }
            field.referenceUuid = resolved.referenceUuid;
            field.referenceTypeUuid = resolved.referenceTypeUuid;
        }
        return true;
    };
    std::u16string recorderUuid;
    std::u16string recorderText;
    if (informationRegister) {
        if (prepared.fields.empty()) {
            setError(error, u"Регистр сведений без измерений и ресурсов платформа не "
                            u"принимает: укажите хотя бы одно поле");
            return false;
        }
        bool hasDimension = false;
        bool hasResource = false;
        if (!prepareRegisterFields(prepared.fields, &hasDimension, &hasResource)) {
            return false;
        }
        if (!hasDimension) {
            setError(error, u"Регистр сведений без измерений платформа не принимает: "
                            u"добавьте хотя бы одно измерение");
            return false;
        }
    } else if (accumulationRegister || accountingRegister) {
        const std::u16string registerTitle = accountingRegister ? u"Регистр бухгалтерии"
                                                                : u"Регистр накопления";
        if (prepared.fields.empty()) {
            setError(error, registerTitle + u" без ресурсов платформа не принимает: "
                              u"добавьте хотя бы один ресурс");
            return false;
        }
        bool hasDimension = false;
        bool hasResource = false;
        if (!prepareRegisterFields(prepared.fields, &hasDimension, &hasResource)) {
            return false;
        }
        if (!hasResource) {
            setError(error, registerTitle + u" без ресурсов платформа не принимает: "
                              u"добавьте хотя бы один ресурс");
            return false;
        }
        if (accountingRegister) {
            // Ресурсы регистра бухгалтерии — числа: другого типа платформа в
            // этом виде не принимает.
            for (const InformationRegisterFieldDraft& field : prepared.fields) {
                if (field.kind == InformationRegisterFieldKind::Resource &&
                    field.attributeKind != AttributeKind::Number) {
                    setError(error, u"Ресурсы регистра бухгалтерии числовые: поле «" +
                                        field.name + u"» имеет другой тип");
                    return false;
                }
            }
        }
        // Платформа не принимает регистр без документа-регистратора, поэтому
        // документ ищется и его описатель правится тем же применением.
        std::u16string recorderName = v8::base::trim(prepared.recorder);
        if (recorderName.rfind(u"Document.", 0) == 0) {
            recorderName.erase(0, 9);
            recorderName = v8::base::trim(recorderName);
        }
        if (recorderName.empty()) {
            setError(error, u"Укажите документ-регистратор: платформа не принимает регистр, "
                            u"движения которого не записывает ни один документ");
            return false;
        }
        const detail::ObjectKindEntry* documentEntry = findObjectKindEntry(u"Document");
        if (documentEntry == nullptr) {
            setError(error, u"В конфигурации нет вида «Документ»: регистр не может получить "
                            u"регистратора");
            return false;
        }
        ObjectHeader recorderHeader;
        if (!findObjectByName(rows, configText, *documentEntry, recorderName, &recorderUuid,
                              &recorderHeader, &recorderText, error)) {
            return false;
        }
    } else if (!prepared.fields.empty()) {
        setError(error, u"Поля задаются только у регистров");
        return false;
    }
    const std::optional<std::u16string> descriptor = renderObjectText(
        *entry, ObjectReferenceScope{&rows, &configText}, uuid, name, draft.synonym,
        draft.comment, draft.properties, error);
    if (!descriptor.has_value()) {
        return false;
    }
    std::u16string descriptorText = *descriptor;
    if (informationRegister &&
        !replaceInformationRegisterFields(&descriptorText, prepared.fields, error)) {
        return false;
    }
    if (accumulationRegister &&
        !replaceAccumulationRegisterFields(&descriptorText, prepared.fields, error)) {
        return false;
    }
    if (accountingRegister &&
        !replaceAccountingRegisterFields(&descriptorText, prepared.fields, error)) {
        return false;
    }
    std::u16string updatedRecorderText;
    if ((accumulationRegister || accountingRegister) &&
        !appendAccumulationRegisterRecorder(recorderText, uuid, &updatedRecorderText, error)) {
        return false;
    }
    if (!draft.values.empty()) {
        if (entry->valuesCollectionUuid == nullptr) {
            setError(error, u"У вида «" + std::u16string(entry->title) +
                                u"» нет значений: значения задаются только у вида, в описателе "
                                u"которого есть их коллекция (перечисление)");
            return false;
        }
        if (!replaceObjectValuesInText(&descriptorText, entry->valuesCollectionUuid,
                                       draft.values, error)) {
            return false;
        }
    }
    const std::optional<std::u16string> updatedConfig =
        addToClassList(configText, entry->collectionUuid, uuid, error);
    if (!updatedConfig.has_value()) {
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
    // Payload-файлы по умолчанию: общая форма создаётся пустой, поэтому её тело
    // пишется вместе с описателем (ADR-0108); у модуля команды значения по
    // умолчанию нет — его создаёт `setpayload`.
    struct PayloadWrite {
        std::u16string name;
        std::vector<std::uint8_t> bytes;
    };
    std::vector<PayloadWrite> payloadWrites;
    for (const detail::ObjectKindPayloadEntry& payload : entry->payloads) {
        if (payload.defaultBytes == nullptr || payload.defaultSize == 0) {
            continue;
        }
        PayloadWrite write;
        write.name = uuid + u"." + payload.suffix;
        write.bytes.assign(payload.defaultBytes, payload.defaultBytes + payload.defaultSize);
        updatedVersions = upsertVersion(*updatedVersions, write.name, error);
        if (!updatedVersions.has_value()) {
            return false;
        }
        payloadWrites.push_back(std::move(write));
    }
    // Документ-регистратор получает ссылку на регистр тем же применением:
    // описатель документа и его версия готовятся до записи.
    const FileRow* recorderRow = nullptr;
    if (accumulationRegister || accountingRegister) {
        recorderRow = findFile(rows, recorderUuid);
        if (recorderRow == nullptr) {
            setError(error, u"В конфигурации нет файла документа-регистратора");
            return false;
        }
        updatedVersions = upsertVersion(*updatedVersions, recorderUuid, error);
        if (!updatedVersions.has_value()) {
            return false;
        }
    }
    // Таблица вида создаётся до записи описателя: описатель в применённой
    // конфигурации без таблицы не дал бы платформе открыть базу, а лишняя
    // таблица без описателя — тот же безвредный «хвост», что оставляет
    // платформа при удалении объекта (ADR-0044, ADR-0113).
    std::uint32_t tableNumber = 0;
    if (accountingRegister) {
        // Таблиц у регистра бухгалтерии до четырёх, и их состав зависит от
        // настроек описателя, поэтому они создаются после сборки описателя.
        AccountingRegisterSettings settings;
        if (!parseAccountingRegisterSettings(descriptorText, &settings, error)) {
            return false;
        }
        if (!createAccountingRegisterTables(editor, uuid, prepared.fields, settings,
                                            settings.chartUuid, recorderUuid, &tableNumber,
                                            error)) {
            return false;
        }
    } else if (entry->createsTables &&
               !createObjectTable(editor, *entry, prepared, recorderUuid, uuid, &tableNumber,
                                  error)) {
        return false;
    }
    // Первым пишется описатель: если позже что-то сорвётся, в конфигурации
    // останется невидимый файл, а не элемент списка без файла.
    const std::vector<std::uint8_t> descriptorPayload = encodePayload(descriptorText);
    if (!appendFileRow(editor, kConfigTable, uuid, u"0", numberText(descriptorPayload.size()),
                       u"0", v8::storage::deflateStored(descriptorPayload), error)) {
        return false;
    }
    if (accumulationRegister || accountingRegister) {
        const std::vector<std::uint8_t> recorderPayload = encodePayload(updatedRecorderText);
        if (!replaceFileRow(editor, kConfigTable, *recorderRow,
                            v8::storage::deflateStored(recorderPayload), recorderPayload.size(),
                            error)) {
            return false;
        }
    }
    for (const PayloadWrite& write : payloadWrites) {
        if (!appendFileRow(editor, kConfigTable, write.name, u"0",
                           numberText(write.bytes.size()), u"0",
                           v8::storage::deflateStored(write.bytes), error)) {
            return false;
        }
    }
    const std::vector<std::uint8_t> configPayload = encodePayload(*updatedConfig);
    if (!replaceFileRow(editor, kConfigTable, *configRow,
                        v8::storage::deflateStored(configPayload), configPayload.size(), error)) {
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

bool updateObject(DatabaseEditor& editor, const ObjectUpdate& update, ObjectResult* result,
                  std::u16string* error) {
    const detail::ObjectKindEntry* entry = findObjectKindEntry(update.kind);
    if (entry == nullptr) {
        setError(error, unknownObjectKindMessage(update.kind));
        return false;
    }
    if (std::u16string_view(entry->id) == u"InformationRegister") {
        for (const auto& [key, value] : update.properties) {
            if (v8::base::equalsIgnoreCase(key, u"PERIODICITY")) {
                setError(error, u"Смена периодичности регистра сведений перестраивает "
                                u"таблицу: пока это делает платформа");
                return false;
            }
        }
    }
    if (std::u16string_view(entry->id) == u"AccumulationRegister") {
        for (const auto& [key, value] : update.properties) {
            if (v8::base::equalsIgnoreCase(key, u"REGISTERTYPE")) {
                setError(error, u"Смена вида регистра накопления перестраивает таблицы "
                                u"движений и итогов: пока это делает платформа");
                return false;
            }
        }
    }
    if (std::u16string_view(entry->id) == u"AccountingRegister") {
        for (const auto& [key, value] : update.properties) {
            if (v8::base::equalsIgnoreCase(key, u"CORRESPONDENCE") ||
                v8::base::equalsIgnoreCase(key, u"TOTALSSPLITTING") ||
                v8::base::equalsIgnoreCase(key, u"PERIODADJUSTMENT") ||
                v8::base::equalsIgnoreCase(key, u"CHARTOFACCOUNTS")) {
                // Состав таблиц и блок стандартных реквизитов зависят от этих
                // настроек: перестроение пока делает платформа.
                setError(error, u"Смена настройки «" + std::u16string(key) +
                                    u"» перестраивает таблицы регистра бухгалтерии: пока это "
                                    u"делает платформа");
                return false;
            }
        }
    }
    if (entry->storage == ObjectKindStorage::Staged) {
        setError(error, u"Вид «" + std::u16string(entry->title) +
                            u"» пишется в неприменённую конфигурацию — эта ветка движка ещё "
                            u"не реализована");
        return false;
    }
    std::vector<FileRow> rows;
    std::u16string configText;
    bool configurationCreated = false;
    std::size_t cachesReset = 0;
    if (!loadWorkingConfiguration(editor, &rows, &configText, nullptr,
                                  &configurationCreated, &cachesReset, error)) {
        return false;
    }
    std::u16string uuid;
    ObjectHeader header;
    std::u16string objectText;
    if (!findObjectByName(rows, configText, *entry, update.name, &uuid, &header, &objectText,
                          error)) {
        return false;
    }
    const FileRow* objectRow = findFile(rows, uuid);
    if (objectRow == nullptr) {
        setError(error, u"В конфигурации нет файла объекта " + uuid);
        return false;
    }
    const std::u16string newName = update.newName.has_value()
                                       ? v8::base::trim(*update.newName)
                                       : header.name;
    if (!isValidObjectName(newName)) {
        setError(error, invalidNameMessage(newName));
        return false;
    }
    const std::u16string newSynonym = update.synonym.value_or(header.synonym);
    const std::u16string newComment = update.comment.value_or(header.comment);
    const bool renamed = newName != header.name;
    if (renamed && objectNameTaken(rows, configText, *entry, newName, uuid)) {
        setError(error, u"«" + std::u16string(entry->title) + u" «" + newName +
                            u"» уже есть в конфигурации");
        return false;
    }
    struct TextReplacement {
        std::size_t start = 0;
        std::size_t end = 0;
        std::u16string text;
    };
    std::vector<TextReplacement> replacements;
    std::vector<CapturedObjectProperty> captured;
    const ObjectReferenceScope scope{&rows, &configText};
    if (!update.properties.empty()) {
        if (!captureObjectProperties(objectText, propertyCaptureTemplate(*entry), &captured,
                                     error)) {
            return false;
        }
    }
    for (const auto& [rawKey, rawValue] : update.properties) {
        const detail::ObjectKindPropertyEntry* property = findKindProperty(*entry, rawKey);
        if (property == nullptr) {
            setError(error, u"У вида «" + std::u16string(entry->title) + u"» нет свойства «" +
                                v8::base::trim(rawKey) + u"»");
            return false;
        }
        std::u16string value;
        if (!resolveObjectPropertyValue(*property, scope, rawValue, &value, error)) {
            return false;
        }
        // Очищенное свойство с автоматическим умолчанием (файл публикации
        // web-сервиса) снова заполняется по имени объекта.
        if (property->autoValue != nullptr && v8::base::trim(value).empty()) {
            const std::vector<std::pair<std::u16string, std::u16string>> autoValues{
                {u"UUID", uuid},
                {u"NAME", quoteString(newName)},
                {u"RAWNAME", newName},
            };
            std::u16string expanded;
            if (!applyObjectPlaceholders(property->autoValue, autoValues, &expanded, error)) {
                return false;
            }
            value = std::move(expanded);
        }
        if (property->required && objectPropertyValueMissing(*property, value)) {
            setError(error, u"Свойство «" + std::u16string(property->title) + u"» вида «" +
                                std::u16string(entry->title) + u"» обязательно: пустым его "
                                u"оставить нельзя");
            return false;
        }
        const auto found = std::find_if(captured.begin(), captured.end(), [&](const auto& item) {
            return v8::base::equalsIgnoreCase(item.key, property->key);
        });
        if (found == captured.end()) {
            setError(error, u"В описателе объекта нет свойства «" +
                                std::u16string(property->key) + u"»");
            return false;
        }
        if (v8::base::trim(found->value) == value) {
            continue;
        }
        // Тип значения и раскладка таблицы плана видов характеристик зависят от
        // этих свойств: смена перестраивает таблицу и типы зависимых объектов,
        // поэтому её пока выполняет платформа (ADR-0123).
        if (std::u16string_view(entry->id) == u"ChartOfCharacteristicTypes" &&
            (v8::base::equalsIgnoreCase(property->key, u"CODELENGTH") ||
             v8::base::equalsIgnoreCase(property->key, u"DESCRIPTIONLENGTH") ||
             v8::base::equalsIgnoreCase(property->key, u"HIERARCHICAL") ||
             v8::base::equalsIgnoreCase(property->key, u"TYPE")) &&
            withoutCarriageReturns(found->value) != withoutCarriageReturns(value)) {
            setError(error, u"Смена свойства «" + std::u16string(property->title) +
                                u"» плана видов характеристик перестраивает таблицу и типы "
                                u"зависимых объектов: пока это делает платформа");
            return false;
        }
        replacements.push_back({found->start, found->end, std::move(value)});
    }
    if (renamed) {
        replacements.push_back({header.nameStart, header.nameEnd, quoteString(newName)});
    }
    if (newSynonym != header.synonym) {
        replacements.push_back(
            {header.synonymStart, header.synonymEnd, localizedList(newSynonym)});
    }
    if (newComment != header.comment) {
        replacements.push_back({header.commentStart, header.commentEnd, quoteString(newComment)});
    }
    if (replacements.empty()) {
        if (result != nullptr) {
            result->uuid = uuid;
            result->name = newName;
            result->configurationCreated = configurationCreated;
            result->cachesReset = cachesReset;
        }
        return true;
    }
    // Замены идут от конца текста к началу, поэтому позиции ещё не сдвинуты.
    // Описатель, записанный платформой, использует CRLF — новые значения
    // пишутся той же раскладкой, чтобы файл остался однородным.
    if (objectText.find(u"\r\n") != std::u16string::npos) {
        for (TextReplacement& replacement : replacements) {
            replacement.text = withCarriageReturns(replacement.text);
        }
    }
    std::sort(replacements.begin(), replacements.end(),
              [](const TextReplacement& lhs, const TextReplacement& rhs) {
                  return lhs.start > rhs.start;
              });
    for (const TextReplacement& replacement : replacements) {
        objectText.replace(replacement.start, replacement.end - replacement.start,
                           replacement.text);
    }
    const FileRow* versionsRow = nullptr;
    std::u16string versionsText;
    if (!readVersionsRow(rows, &versionsRow, &versionsText, error)) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions = upsertVersion(versionsText, uuid, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> payload = encodePayload(objectText);
    if (!replaceFileRow(editor, kConfigTable, *objectRow, v8::storage::deflateStored(payload),
                        payload.size(), error)) {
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
        result->name = newName;
        result->configurationCreated = configurationCreated;
        result->cachesReset = removedCaches;
    }
    return true;
}

bool removeObject(DatabaseEditor& editor, std::u16string_view kind, std::u16string_view name,
                  std::u16string* error) {
    const detail::ObjectKindEntry* entry = findObjectKindEntry(kind);
    if (entry == nullptr) {
        setError(error, unknownObjectKindMessage(kind));
        return false;
    }
    if (entry->storage == ObjectKindStorage::Staged) {
        setError(error, u"Вид «" + std::u16string(entry->title) +
                            u"» пишется в неприменённую конфигурацию — эта ветка движка ещё "
                            u"не реализована");
        return false;
    }
    std::vector<FileRow> rows;
    std::u16string configText;
    const FileRow* configRow = nullptr;
    bool configurationCreated = false;
    std::size_t cachesReset = 0;
    if (!loadWorkingConfiguration(editor, &rows, &configText, &configRow,
                                  &configurationCreated, &cachesReset, error)) {
        return false;
    }
    std::u16string uuid;
    ObjectHeader header;
    if (!findObjectByName(rows, configText, *entry, name, &uuid, &header, nullptr, error)) {
        return false;
    }
    const std::optional<std::u16string> updatedConfig =
        removeFromClassList(configText, entry->collectionUuid, uuid, error);
    if (!updatedConfig.has_value()) {
        return false;
    }
    const FileRow* versionsRow = nullptr;
    std::u16string versionsText;
    if (!readVersionsRow(rows, &versionsRow, &versionsText, error)) {
        return false;
    }
    const std::vector<std::u16string> names = objectFileNames(rows, uuid);
    std::optional<std::u16string> updatedVersions =
        removeVersionEntries(versionsText, names, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    // Регистр накопления и бухгалтерии удаляется вместе со ссылкой в
    // документе-регистраторе: иначе документ ссылался бы на несуществующий
    // объект (ADR-0119, ADR-0121).
    std::vector<std::pair<const FileRow*, std::u16string>> documentUpdates;
    if (std::u16string_view(entry->id) == u"AccumulationRegister" ||
        std::u16string_view(entry->id) == u"AccountingRegister") {
        for (const FileRow& row : rows) {
            if (row.name.find(u'.') != std::u16string::npos) {
                continue;
            }
            const std::optional<std::u16string> documentText =
                decodePayload(row.stored, nullptr);
            if (!documentText.has_value() || !isDocumentDescriptorText(*documentText)) {
                continue;
            }
            std::u16string updatedDocument;
            bool changed = false;
            if (!removeAccumulationRegisterRecorder(*documentText, uuid, &updatedDocument,
                                                    &changed, error)) {
                return false;
            }
            if (!changed) {
                continue;
            }
            updatedVersions = upsertVersion(*updatedVersions, row.name, error);
            if (!updatedVersions.has_value()) {
                return false;
            }
            documentUpdates.emplace_back(&row, std::move(updatedDocument));
        }
    }
    const std::vector<std::uint8_t> configPayload = encodePayload(*updatedConfig);
    if (!replaceFileRow(editor, kConfigTable, *configRow,
                        v8::storage::deflateStored(configPayload), configPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(),
                        error)) {
        return false;
    }
    for (const auto& [row, documentText] : documentUpdates) {
        const std::vector<std::uint8_t> documentPayload = encodePayload(documentText);
        if (!replaceFileRow(editor, kConfigTable, *row,
                            v8::storage::deflateStored(documentPayload),
                            documentPayload.size(), error)) {
            return false;
        }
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
    return true;
}

bool listObjectValues(const std::filesystem::path& databasePath, std::u16string_view kind,
                      std::u16string_view name, std::vector<ObjectValueInfo>* values,
                      std::u16string* error) {
    if (values == nullptr) {
        setError(error, u"Не передан приёмник значений");
        return false;
    }
    values->clear();
    const detail::ObjectKindEntry* entry = findObjectKindEntry(kind);
    if (entry == nullptr) {
        setError(error, unknownObjectKindMessage(kind));
        return false;
    }
    // Вид без коллекции значений — пустой список, а не ошибка: так вызывающий
    // код одинаково обходит все виды (ADR-0112).
    if (entry->valuesCollectionUuid == nullptr) {
        return true;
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
    std::u16string uuid;
    ObjectHeader header;
    std::u16string text;
    if (!findObjectByName(rows, configText, *entry, name, &uuid, &header, &text, error)) {
        return false;
    }
    return readObjectValues(text, entry->valuesCollectionUuid, values, error);
}

bool writeObjectValues(DatabaseEditor& editor, std::u16string_view kind, std::u16string_view name,
                       const std::vector<ObjectValueInfo>& values, ObjectResult* result,
                       std::u16string* error) {
    const detail::ObjectKindEntry* entry = findObjectKindEntry(kind);
    if (entry == nullptr) {
        setError(error, unknownObjectKindMessage(kind));
        return false;
    }
    if (entry->storage == ObjectKindStorage::Staged) {
        setError(error, u"Вид «" + std::u16string(entry->title) +
                            u"» пишется в неприменённую конфигурацию — эта ветка движка ещё "
                            u"не реализована");
        return false;
    }
    if (entry->valuesCollectionUuid == nullptr) {
        setError(error, u"У вида «" + std::u16string(entry->title) + u"» нет значений");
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
    std::u16string uuid;
    ObjectHeader header;
    std::u16string objectText;
    if (!findObjectByName(rows, configText, *entry, name, &uuid, &header, &objectText, error)) {
        return false;
    }
    const FileRow* objectRow = findFile(rows, uuid);
    if (objectRow == nullptr) {
        setError(error, u"В конфигурации нет файла объекта " + uuid);
        return false;
    }
    if (!replaceObjectValuesInText(&objectText, entry->valuesCollectionUuid, values, error)) {
        return false;
    }
    const FileRow* versionsRow = nullptr;
    std::u16string versionsText;
    if (!readVersionsRow(rows, &versionsRow, &versionsText, error)) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions = upsertVersion(versionsText, uuid, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> payload = encodePayload(objectText);
    if (!replaceFileRow(editor, kConfigTable, *objectRow, v8::storage::deflateStored(payload),
                        payload.size(), error)) {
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
        result->name = header.name;
        result->configurationCreated = configurationCreated;
        result->cachesReset = removedCaches;
    }
    return true;
}

bool readObjectPayload(const std::filesystem::path& databasePath, std::u16string_view kind,
                       std::u16string_view name, std::u16string_view suffix,
                       std::u16string* text, std::u16string* error) {
    if (text == nullptr) {
        setError(error, u"Не передан приёмник текста payload");
        return false;
    }
    text->clear();
    const detail::ObjectKindEntry* entry = nullptr;
    const detail::ObjectKindPayloadEntry* payload = nullptr;
    std::u16string descriptorText;
    std::vector<std::uint8_t> stored;
    bool present = false;
    if (!findObjectPayloadFile(databasePath, kind, name, suffix, &entry, &payload, &descriptorText,
                               &present, &stored, error)) {
        return false;
    }
    if (payloadIsBinary(*payload)) {
        setError(error, u"Payload «" + std::u16string(payload->suffix) + u"» вида «" +
                            std::u16string(entry->title) + u"» хранится байтами — используйте "
                            u"readObjectPayloadBytes");
        return false;
    }
    if (!present) {
        return true;
    }
    if (payload->kind == ObjectPayloadKind::Module) {
        const std::optional<std::u16string> moduleText = decodeModulePayload(stored);
        if (!moduleText.has_value()) {
            setError(error, u"Не удалось прочитать текст модуля из payload «" +
                                v8::base::trim(name) + u"»");
            return false;
        }
        *text = *moduleText;
        return true;
    }
    const std::optional<std::u16string> formText = cf::decodeText(stored);
    if (!formText.has_value()) {
        setError(error, u"Не удалось прочитать текст формы из payload «" +
                            v8::base::trim(name) + u"»");
        return false;
    }
    *text = *formText;
    return true;
}

bool readObjectPayloadBytes(const std::filesystem::path& databasePath,
                            std::u16string_view kind, std::u16string_view name,
                            std::u16string_view suffix, std::vector<std::uint8_t>* bytes,
                            std::u16string* error) {
    if (bytes == nullptr) {
        setError(error, u"Не передан приёмник байтов payload");
        return false;
    }
    bytes->clear();
    const detail::ObjectKindEntry* entry = nullptr;
    const detail::ObjectKindPayloadEntry* payload = nullptr;
    std::u16string descriptorText;
    std::vector<std::uint8_t> stored;
    bool present = false;
    if (!findObjectPayloadFile(databasePath, kind, name, suffix, &entry, &payload, &descriptorText,
                               &present, &stored, error)) {
        return false;
    }
    if (!present) {
        return true;
    }
    bool base64 = true;
    if (!payloadBase64Layout(*entry, *payload, descriptorText, &base64, error)) {
        return false;
    }
    if (payload->kind == ObjectPayloadKind::Picture) {
        const std::optional<std::u16string> text = cf::decodeText(stored);
        if (!text.has_value()) {
            setError(error, u"Не удалось прочитать текст payload картинки «" +
                                v8::base::trim(name) + u"»");
            return false;
        }
        bool transparent = false;
        return parsePicturePayload(*text, &transparent, bytes, error);
    }
    if (payload->kind == ObjectPayloadKind::Binary && base64) {
        const std::optional<std::u16string> text = cf::decodeText(stored);
        if (!text.has_value()) {
            setError(error, u"Не удалось прочитать текст payload макета «" +
                                v8::base::trim(name) + u"»");
            return false;
        }
        return parseBinaryPayload(*text, bytes, error);
    }
    // Тело формы, модуль, макет с сырым телом: байты payload как они лежат.
    *bytes = std::move(stored);
    return true;
}

bool picturePayloadBytes(std::u16string_view payloadText, std::vector<std::uint8_t>* bytes,
                         bool* transparent, std::u16string* error) {
    if (bytes == nullptr || transparent == nullptr) {
        setError(error, u"Не передан приёмник картинки");
        return false;
    }
    bytes->clear();
    *transparent = false;
    return parsePicturePayload(payloadText, transparent, bytes, error);
}

bool writeObjectPayload(DatabaseEditor& editor, std::u16string_view kind,
                        std::u16string_view name, std::u16string_view suffix,
                        std::u16string_view text, ObjectResult* result,
                        std::u16string* error) {
    const detail::ObjectKindEntry* entry = findObjectKindEntry(kind);
    if (entry == nullptr) {
        setError(error, unknownObjectKindMessage(kind));
        return false;
    }
    if (entry->storage == ObjectKindStorage::Staged) {
        setError(error, u"Вид «" + std::u16string(entry->title) +
                            u"» пишется в неприменённую конфигурацию — эта ветка движка ещё "
                            u"не реализована");
        return false;
    }
    const detail::ObjectKindPayloadEntry* payload = findKindPayload(*entry, suffix);
    if (payload == nullptr) {
        setError(error, unknownPayloadMessage(*entry, suffix));
        return false;
    }
    if (payloadIsBinary(*payload)) {
        setError(error, u"Payload «" + std::u16string(payload->suffix) + u"» вида «" +
                            std::u16string(entry->title) + u"» хранится байтами — используйте "
                            u"writeObjectPayloadBytes");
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
    std::u16string uuid;
    ObjectHeader header;
    if (!findObjectByName(rows, configText, *entry, name, &uuid, &header, nullptr, error)) {
        return false;
    }
    const std::u16string fileName = uuid + u"." + payload->suffix;
    const FileRow* payloadRow = findFile(rows, fileName);
    std::vector<std::uint8_t> bytes;
    if (payload->kind == ObjectPayloadKind::Module) {
        // Флаги `info` существующего модуля сохраняются байт в байт: в них
        // лежит то, чего движок пока не понимает (компиляция, контекст).
        std::vector<std::uint8_t> info = textWithBom(kModuleInfoDefault);
        if (payloadRow != nullptr) {
            const std::optional<std::vector<std::uint8_t>> existing =
                v8::storage::inflateRaw(payloadRow->stored, v8::storage::kDefaultInflateLimit,
                                        error);
            if (!existing.has_value()) {
                return false;
            }
            info = moduleInfoBytes(*existing);
        }
        std::u16string containerError;
        bytes = buildModuleContainer(info, text, &containerError);
        if (bytes.empty()) {
            setError(error, containerError);
            return false;
        }
    } else {
        bytes = encodePayload(text);
    }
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
    const std::vector<std::uint8_t> stored = v8::storage::deflateStored(bytes);
    if (payloadRow == nullptr) {
        if (!appendFileRow(editor, kConfigTable, fileName, u"0", numberText(bytes.size()), u"0",
                           stored, error)) {
            return false;
        }
    } else if (!replaceFileRow(editor, kConfigTable, *payloadRow, stored, bytes.size(), error)) {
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
        result->name = v8::base::trim(name);
        result->configurationCreated = configurationCreated;
        result->cachesReset = cachesReset;
    }
    return true;
}

bool writeObjectPayloadBytes(DatabaseEditor& editor, std::u16string_view kind,
                             std::u16string_view name, std::u16string_view suffix,
                             const std::vector<std::uint8_t>& bytes, ObjectResult* result,
                             std::u16string* error) {
    const detail::ObjectKindEntry* entry = findObjectKindEntry(kind);
    if (entry == nullptr) {
        setError(error, unknownObjectKindMessage(kind));
        return false;
    }
    if (entry->storage == ObjectKindStorage::Staged) {
        setError(error, u"Вид «" + std::u16string(entry->title) +
                            u"» пишется в неприменённую конфигурацию — эта ветка движка ещё "
                            u"не реализована");
        return false;
    }
    const detail::ObjectKindPayloadEntry* payload = findKindPayload(*entry, suffix);
    if (payload == nullptr) {
        setError(error, unknownPayloadMessage(*entry, suffix));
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
    std::u16string uuid;
    ObjectHeader header;
    if (!findObjectByName(rows, configText, *entry, name, &uuid, &header, nullptr, error)) {
        return false;
    }
    const FileRow* descriptorRow = findFile(rows, uuid);
    if (descriptorRow == nullptr) {
        setError(error, u"В конфигурации нет описателя объекта «" + v8::base::trim(name) + u"»");
        return false;
    }
    const std::optional<std::u16string> descriptor = decodePayload(descriptorRow->stored, error);
    if (!descriptor.has_value()) {
        return false;
    }
    bool base64 = true;
    if (!payloadBase64Layout(*entry, *payload, *descriptor, &base64, error)) {
        return false;
    }
    const std::u16string fileName = uuid + u"." + payload->suffix;
    const FileRow* payloadRow = findFile(rows, fileName);
    std::vector<std::uint8_t> payloadBytes;
    if (payload->kind == ObjectPayloadKind::Picture) {
        // Прозрачность — свойство картинки, а не файла: при замене изображения
        // она остаётся прежней, размер файла платформа берёт из самого файла.
        bool transparent = false;
        if (payloadRow != nullptr) {
            const std::optional<std::vector<std::uint8_t>> existing =
                v8::storage::inflateRaw(payloadRow->stored, v8::storage::kDefaultInflateLimit,
                                        error);
            if (!existing.has_value()) {
                return false;
            }
            const std::optional<std::u16string> text = cf::decodeText(*existing);
            if (!text.has_value()) {
                setError(error, u"Не удалось прочитать текст payload картинки «" +
                                    v8::base::trim(name) + u"»");
                return false;
            }
            pictureTransparency(*text, &transparent);
        }
        payloadBytes = encodePayload(renderPicturePayload(bytes, transparent));
    } else if (payload->kind == ObjectPayloadKind::Binary && base64) {
        payloadBytes = encodePayload(renderBinaryPayload(bytes));
    } else {
        payloadBytes = bytes;
    }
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
    const std::vector<std::uint8_t> stored = v8::storage::deflateStored(payloadBytes);
    if (payloadRow == nullptr) {
        if (!appendFileRow(editor, kConfigTable, fileName, u"0", numberText(payloadBytes.size()),
                           u"0", stored, error)) {
            return false;
        }
    } else if (!replaceFileRow(editor, kConfigTable, *payloadRow, stored, payloadBytes.size(),
                               error)) {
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
        result->name = v8::base::trim(name);
        result->configurationCreated = configurationCreated;
        result->cachesReset = cachesReset;
    }
    return true;
}
