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

/// Значение свойства объекта: именованное (`category=ActionsPanel`) заменяется
/// числом платформы из `valueMappings`; число принимается как есть.  Незнакомое
/// имя — ошибка, иначе в описатель попала бы строка, которую платформа не
/// поймёт.
bool resolveObjectPropertyValue(const detail::ObjectKindEntry& entry,
                                std::u16string_view key, const std::u16string& rawValue,
                                std::u16string* value, std::u16string* error) {
    const std::u16string trimmed = v8::base::trim(rawValue);
    bool hasMapping = false;
    if (entry.valueMappings != nullptr) {
        const std::u16string_view mappings(entry.valueMappings);
        std::size_t start = 0;
        while (start <= mappings.size()) {
            const std::size_t semi = mappings.find(u';', start);
            const std::u16string_view section =
                mappings.substr(start, semi == std::u16string_view::npos
                                           ? std::u16string_view::npos
                                           : semi - start);
            if (!section.empty()) {
                const std::size_t equal = section.find(u'=');
                if (equal != std::u16string_view::npos &&
                    v8::base::equalsIgnoreCase(section.substr(0, equal), key)) {
                    hasMapping = true;
                    std::size_t itemStart = equal + 1;
                    while (itemStart <= section.size()) {
                        const std::size_t comma = section.find(u',', itemStart);
                        const std::u16string_view item =
                            section.substr(itemStart, comma == std::u16string_view::npos
                                                         ? std::u16string_view::npos
                                                         : comma - itemStart);
                        const std::size_t colon = item.find(u':');
                        if (colon != std::u16string_view::npos &&
                            v8::base::equalsIgnoreCase(
                                v8::base::trim(item.substr(colon + 1)), trimmed)) {
                            *value = v8::base::trim(item.substr(0, colon));
                            return true;
                        }
                        if (comma == std::u16string_view::npos) {
                            break;
                        }
                        itemStart = comma + 1;
                    }
                    break;
                }
            }
            if (semi == std::u16string_view::npos) {
                break;
            }
            start = semi + 1;
        }
    }
    if (trimmed.empty()) {
        setError(error, u"Пустое значение свойства «" + std::u16string(key) + u"»");
        return false;
    }
    if (hasMapping) {
        for (const char16_t ch : trimmed) {
            if (!isDigit16(ch)) {
                setError(error, u"Недопустимое значение свойства «" + std::u16string(key) +
                                    u"»: «" + trimmed + u"»");
                return false;
            }
        }
    }
    *value = trimmed;
    return true;
}

/// Текст нового описателя: шаблон вида с UUID, именем, синонимом, комментарием
/// и значениями по умолчанию; переданные свойства перекрывают умолчания.
std::optional<std::u16string> renderObjectText(
    const detail::ObjectKindEntry& entry, const std::u16string& uuid,
    const std::u16string& name, const std::u16string& synonym,
    const std::u16string& comment,
    const std::vector<std::pair<std::u16string, std::u16string>>& properties,
    std::u16string* error) {
    std::vector<std::pair<std::u16string, std::u16string>> values;
    values.emplace_back(u"UUID", uuid);
    values.emplace_back(u"NAME", quoteString(name));
    values.emplace_back(u"SYNONYM", localizedList(synonym));
    values.emplace_back(u"COMMENT", quoteString(comment));
    appendDefaultPlaceholders(entry.defaults, &values);
    for (const auto& [rawKey, rawValue] : properties) {
        std::u16string key = v8::base::trim(rawKey);
        for (char16_t& ch : key) {
            if (ch >= u'a' && ch <= u'z') {
                ch = static_cast<char16_t>(ch - u'a' + u'A');
            }
        }
        auto found = std::find_if(values.begin(), values.end(),
                                  [&key](const auto& pair) { return pair.first == key; });
        if (found == values.end()) {
            setError(error, u"У вида «" + std::u16string(entry.title) + u"» нет свойства «" +
                                rawKey + u"»");
            return std::nullopt;
        }
        std::u16string value;
        if (!resolveObjectPropertyValue(entry, key, rawValue, &value, error)) {
            return std::nullopt;
        }
        found->second = value;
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
            info.collectionUuid = entry->collectionUuid;
            info.storage = entry->storage;
            info.createsTables = entry->createsTables;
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
    if (rawText != nullptr) {
        *rawText = std::move(text);
    }
    return true;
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
    const std::optional<std::u16string> descriptor =
        renderObjectText(*entry, uuid, name, draft.synonym, draft.comment, draft.properties,
                         error);
    if (!descriptor.has_value()) {
        return false;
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
    const std::optional<std::u16string> updatedVersions = upsertVersion(versionsText, uuid, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    // Первым пишется описатель: если позже что-то сорвётся, в конфигурации
    // останется невидимый файл, а не элемент списка без файла.
    const std::vector<std::uint8_t> descriptorPayload = encodePayload(*descriptor);
    if (!appendFileRow(editor, kConfigTable, uuid, u"0", numberText(descriptorPayload.size()),
                       u"0", v8::storage::deflateStored(descriptorPayload), error)) {
        return false;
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
    if (!renamed && newSynonym == header.synonym && newComment == header.comment) {
        if (result != nullptr) {
            result->uuid = uuid;
            result->name = newName;
            result->configurationCreated = configurationCreated;
            result->cachesReset = cachesReset;
        }
        return true;
    }
    // Замены идут от конца текста к началу, поэтому позиции ещё не сдвинуты.
    objectText.replace(header.commentStart, header.commentEnd - header.commentStart,
                       quoteString(newComment));
    objectText.replace(header.synonymStart, header.synonymEnd - header.synonymStart,
                       localizedList(newSynonym));
    objectText.replace(header.nameStart, header.nameEnd - header.nameStart,
                       quoteString(newName));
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
    const std::optional<std::u16string> updatedVersions =
        removeVersionEntries(versionsText, names, error);
    if (!updatedVersions.has_value()) {
        return false;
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
