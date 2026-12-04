namespace {

constexpr char16_t kExchangePlanTabularCollection[] =
    u"52293f4b-f98c-43ea-a80f-41047ae7ab58";
constexpr char16_t kExchangePlanTabularAttributesCollection[] =
    u"888744e1-b616-11d4-9436-004095e12fc7";

/// Собирает элементы коллекции `{guid,N,{…},{…}}` с балансировкой скобок:
/// реквизиты ТЧ плана вложены глубже, чем у справочника, и обычный
/// `nextValueSpan` обрезает элемент на первой вложенной паре.
bool collectPlanCollectionItems(std::u16string_view text, std::u16string_view guid,
                                std::vector<ValueSpan>* items) {
    ValueSpan list;
    std::uint32_t count = 0;
    if (!findCollectionByGuid(text, guid, &list, &count)) {
        return false;
    }
    std::size_t i = list.start + 1;
    while (i < list.end && text[i] != u',') {
        ++i;
    }
    if (i < list.end) {
        ++i;
    }
    while (i < list.end && (text[i] == u' ' || text[i] == u'\r' || text[i] == u'\n')) {
        ++i;
    }
    for (std::uint32_t k = 0; k < count && i < list.end; ++k) {
        while (i < list.end && text[i] != u'{') {
            ++i;
        }
        if (i >= list.end) {
            return false;
        }
        const std::size_t start = i;
        int depth = 0;
        bool quoted = false;
        while (i < list.end) {
            const char16_t ch = text[i];
            if (ch == u'"') {
                if (quoted && i + 1 < list.end && text[i + 1] == u'"') {
                    i += 2;
                    continue;
                }
                quoted = !quoted;
            } else if (!quoted) {
                if (ch == u'{') {
                    ++depth;
                } else if (ch == u'}') {
                    --depth;
                    if (depth == 0) {
                        ++i;
                        break;
                    }
                }
            }
            ++i;
        }
        items->push_back(ValueSpan{start, i});
    }
    return items->size() == count;
}

/// Служебные UUID табличной части плана обмена: четыре типа (ТЧ и строка ТЧ)
/// и UUID самой ТЧ.  Раскладка снята с платформы 8.3.27.
std::u16string buildExchangePlanTabularSectionItem(
    const std::u16string& uuid, const std::u16string& name, const std::u16string& synonym,
    const std::u16string& comment, const std::vector<std::u16string>& attributeItems) {
    std::u16string item = u"{\r\n{1,\r\n{11,";
    for (int i = 0; i < 4; ++i) {
        item += v8::base::Guid::generate().toString();
        item += u",\r\n";
    }
    item += u"{0,\r\n{3,\r\n{1,0," + uuid + u"}," + quoteString(name) + u",\r\n" +
            localizedList(synonym) + u"," + quoteString(comment) +
            u",0,0,00000000-0000-0000-0000-000000000000,0}\r\n},0,\r\n{0},\r\n{0}\r\n},5},1,";
    item += u"\r\n{" + std::u16string(kExchangePlanTabularAttributesCollection) + u"," +
            numberText(static_cast<std::uint32_t>(attributeItems.size())) + u",\r\n";
    for (std::size_t i = 0; i < attributeItems.size(); ++i) {
        if (i != 0) {
            item += u",\r\n";
        }
        item += attributeItems[i];
    }
    item += u"\r\n}\r\n}";
    return item;
}

std::u16string buildExchangePlanTabularDescriptor(
    std::uint32_t ownerNumber, std::uint32_t tableNumber, std::uint32_t lineNumber,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& attributes) {
    const std::u16string crlf = u"\n";
    const std::u16string table = u"_Node" + numberText(ownerNumber) + u"_VT" +
                                 numberText(tableNumber);
    const std::u16string ownerField = u"_NODE" + numberText(ownerNumber) + u"_IDRREF";
    std::u16string text;
    text += u"{\"" + table + u"\",0," + crlf;
    text += u"{\"Fields\"," + crlf;
    text += u"{\"" + ownerField + u"\",\"B\",0,16,0,\"CS\"}," + crlf;
    text += u"{\"_KEYFIELD\",\"B\",0,4,0,\"CS\"}," + crlf;
    text += u"{\"_LINENO" + numberText(lineNumber) + u"\",\"N\",0,5,0,\"CS\"}";
    for (const auto& [fieldNumber, attribute] : attributes) {
        for (const std::u16string& line : attributeFieldLines(fieldNumber, attribute)) {
            text += u"," + crlf + line;
        }
    }
    text += crlf + u"},\n{\"Indexes\"," + crlf;
    std::u16string indexTable = table;
    for (char16_t& ch : indexTable) {
        if (ch >= u'a' && ch <= u'z') {
            ch = static_cast<char16_t>(ch - u'a' + u'A');
        }
    }
    text += u"{\"" + indexTable + u"_SK\",1,\r\n";
    text += u"{\"" + ownerField + u"\",16},\r\n{\"_KEYFIELD\",4}\r\n}";
    text += crlf + u"},\r\n{\"Recordlock\",\"0\"},\r\n{\"Files\",0,0,0}\r\n}";
    return text;
}

std::u16string buildExchangePlanTabularSchemaEntry(
    std::uint32_t ownerNumber, std::uint32_t tableNumber, std::uint32_t lineNumber,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& attributes) {
    const std::u16string crlf = u"\r\n";
    std::u16string text;
    text += u"{\"VT" + numberText(tableNumber) + u"\",\"I\",0,\"Node" +
            numberText(ownerNumber) + u"\"," + crlf;
    text += u"{" + numberText(static_cast<std::uint32_t>(attributes.size()) + 1) + u"," + crlf;
    text += u"{\"LineNo" + numberText(lineNumber) + u"\",0," + crlf;
    text += u"{1," + crlf + u"{\"N\",5,0,\"\",0}" + crlf + u"},\"\",0}";
    for (const auto& [fieldNumber, attribute] : attributes) {
        text += u"," + crlf + u"{\"Fld" + numberText(fieldNumber) + u"\",0," + crlf;
        if (isCompositeReference(attribute)) {
            text += tabularSchemaType(attribute) + u",\"\",0}";
            continue;
        }
        text += u"{1," + crlf + tabularSchemaType(attribute) + crlf + u"},\"\",0}";
    }
    text += crlf + u"},\r\n{0},\r\n{0},1,\"S\",\r\n{0},\r\n{0},\"\",0,0}";
    return text;
}

bool parseExchangePlanTabularItem(std::u16string_view item,
                                  ExchangePlanTabularSectionInfo* info,
                                  std::vector<std::u16string>* attributeNames) {
    cf::TextNode root;
    if (!cf::parseText(item, root, nullptr) || !root.isList() || root.children.size() < 2 ||
        !root.children[0].isList()) {
        return false;
    }
    // Элемент коллекции — обёртка `{ {1,…},1,{реквизиты},0 }`; описание
    // ТЧ лежит в первом узле, а не во втором (в отличие от справочника).
    if (root.children.empty() || !root.children[0].isList()) {
        return false;
    }
    const cf::TextNode& section = root.children[0];
    if (section.children.size() < 2 || !section.children[1].isList()) {
        return false;
    }
    const cf::TextNode& table = section.children[1];
    if (table.children.size() < 6 || !table.children[5].isList()) {
        return false;
    }
    const cf::TextNode& descriptor = table.children[5];
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    readNameSynonymComment(descriptor, &uuid, &name, &synonym, &comment);
    if (uuid.empty() && name.empty()) {
        return false;
    }
    info->uuid = uuid;
    info->name = name;
    info->synonym = synonym;
    info->comment = comment;
    std::vector<ValueSpan> attrs;
    if (collectPlanCollectionItems(item, kExchangePlanTabularAttributesCollection, &attrs)) {
        for (const ValueSpan& span : attrs) {
            AttributeResult attribute;
            if (parseTabularAttribute(item.substr(span.start, span.end - span.start),
                                      &attribute)) {
                info->attributes.push_back(std::move(attribute));
                if (attributeNames != nullptr) {
                    attributeNames->push_back(info->attributes.back().name);
                }
            }
        }
    }
    return true;
}

bool commitExchangePlanText(DatabaseEditor& editor, const std::vector<FileRow>& rows,
                            const FileRow& planRow, const std::u16string& text,
                            std::u16string* error) {
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions =
        bumpVersionEntry(*versionsText, planRow.name, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> planPayload = encodePayload(text);
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, planRow, v8::storage::deflateStored(planPayload),
                        planPayload.size(), error)) {
        return false;
    }
    return replaceFileRow(editor, kConfigTable, *versionsRow,
                          v8::storage::deflateStored(versionsPayload), versionsPayload.size(),
                          error);
}

bool readPlanTableNumber(const std::vector<DbNameEntry>& names, const std::u16string& planUuid,
                         std::uint32_t* number);

std::u16string buildExchangePlanTableDescriptor(std::uint32_t number,
                                                 std::uint32_t codeLength,
                                                 std::uint32_t descriptionLength) {
    const std::u16string table = u"_Node" + numberText(number);
    const std::u16string crlf = u"\n";
    std::u16string text;
    text += u"{\"" + table + u"\",0," + crlf;
    text += u"{\"Fields\"," + crlf;
    text += u"{\"_IDRREF\",\"B\",0,16,0,\"CS\"}," + crlf;
    text += u"{\"_VERSION\",\"RV\",0,0,0,\"CS\"}," + crlf;
    text += u"{\"_MARKED\",\"L\",0,0,0,\"CS\"}," + crlf;
    text += u"{\"_CODE\",\"NVC\",0," + numberText(codeLength) + u",0,\"CI\"}," + crlf;
    text += u"{\"_DESCRIPTION\",\"NVC\",0," + numberText(descriptionLength) + u",0,\"CI\"}," + crlf;
    text += u"{\"_SENTNO\",\"N\",0,10,0,\"CS\"}," + crlf;
    text += u"{\"_RECEIVEDNO\",\"N\",0,10,0,\"CS\"}," + crlf;
    text += u"{\"_PREDEFINEDID\",\"B\",0,16,0,\"CS\"}," + crlf;
    text += u"{\"_LASTUPDATE\",\"DT\",0,0,0,\"CS\"}" + crlf;
    text += u"}," + crlf;
    text += u"{\"Indexes\"," + crlf;
    text += u"{\"_IDRREFIDX\",1," + crlf + u"{\"_IDRREF\",16}" + crlf + u"}," + crlf;
    text += u"{\"_NODE" + numberText(number) + u"_1\",0," + crlf +
            u"{\"_PREDEFINEDID\",16}" + crlf + u"}," + crlf;
    text += u"{\"_NODE" + numberText(number) + u"_2\",1," + crlf +
            u"{\"_CODE\"," + numberText(codeLength) + u"}," + crlf +
            u"{\"_IDRREF\",16}" + crlf + u"}," + crlf;
    text += u"{\"_NODE" + numberText(number) + u"_3\",1," + crlf +
            u"{\"_DESCRIPTION\"," + numberText(descriptionLength) + u"}," + crlf +
            u"{\"_IDRREF\",16}" + crlf + u"}" + crlf;
    text += u"}," + crlf;
    text += u"{\"Recordlock\",\"0\"}," + crlf;
    text += u"{\"Files\",0,0,0}" + crlf;
    text += u"}";
    return text;
}

std::u16string planSchemaStringField(const std::u16string& name, std::uint32_t length) {
    return u"{\"" + name + u"\",0,\r\n{1,\r\n{\"S\"," +
           numberText(0x80000000ull + length) + u",0,\"\",0}\r\n},\"\",0}";
}

std::u16string buildExchangePlanTableSchemaEntry(std::uint32_t number,
                                                 std::uint32_t codeLength,
                                                 std::uint32_t descriptionLength) {
    const std::u16string crlf = u"\r\n";
    std::u16string text;
    text += u"{\"Node" + numberText(number) + u"\",\"N\"," + numberText(number) +
            u",\"\"," + crlf;
    text += u"{9," + crlf;
    text += u"{\"ID\",0," + crlf + u"{1," + crlf + u"{\"R\",0,0,\"Node" +
            numberText(number) + u"\",2}" + crlf + u"},\"\",0}," + crlf;
    text += u"{\"Version\",0," + crlf + u"{1," + crlf + u"{\"V\",0,0,\"\",0}" + crlf +
            u"},\"\",0}," + crlf;
    text += u"{\"Marked\",0," + crlf + u"{1," + crlf + u"{\"L\",0,0,\"\",0}" + crlf +
            u"},\"\",0}," + crlf;
    text += planSchemaStringField(u"Code", codeLength) + u"," + crlf;
    text += planSchemaStringField(u"Description", descriptionLength) + u"," + crlf;
    text += u"{\"SentNo\",0," + crlf + u"{1," + crlf + u"{\"N\",10,0,\"\",0}" + crlf +
            u"},\"\",0}," + crlf;
    text += u"{\"ReceivedNo\",0," + crlf + u"{1," + crlf + u"{\"N\",10,0,\"\",0}" + crlf +
            u"},\"\",0}," + crlf;
    text += u"{\"PredefinedID\",0," + crlf + u"{1," + crlf + u"{\"B\",16,0,\"\",0}" + crlf +
            u"},\"\",0}," + crlf;
    text += u"{\"LastUpdate\",0," + crlf + u"{1," + crlf + u"{\"T\",0,0,\"\",0}" + crlf +
            u"},\"\",0}" + crlf;
    text += u"},{0}," + crlf;
    text += u"{3," + crlf;
    text += u"{\"PredefinedID\",0," + crlf + u"{1,\"PredefinedID\"},0,0,0," + crlf +
            u"{0},0,0}," + crlf;
    text += u"{\"Code\",1," + crlf + u"{2,\"Code\",\"ID\"},0,0,0," + crlf +
            u"{0},0,0}," + crlf;
    text += u"{\"Descr\",1," + crlf + u"{2,\"Description\",\"ID\"},0,0,0," + crlf +
            u"{0},0,0}" + crlf;
    text += u"},1,\"R\"," + crlf + u"{0}," + crlf + u"{0},\"\",0,0}";
    return text;
}

bool ensureExchangePlanTable(DatabaseEditor& editor, const std::vector<FileRow>& rows,
                             const FileRow& planRow, std::u16string_view planText,
                             std::vector<DbNameEntry>* names, std::u16string* dbNamesText,
                             std::uint32_t dbNamesRecord, std::uint32_t* planNumber,
                             std::u16string* error) {
    if (readPlanTableNumber(*names, planRow.name, planNumber)) {
        return true;
    }
    ExchangePlanInfo info;
    info.uuid = planRow.name;
    if (!parseExchangePlanText(planText, &info, error)) {
        return false;
    }
    std::uint32_t maxNumber = 0;
    for (const DbNameEntry& entry : *names) {
        maxNumber = std::max(maxNumber, entry.number);
    }
    const std::uint32_t number = ++maxNumber;
    v8::storage::NewTableSpec spec;
    spec.descriptor = buildExchangePlanTableDescriptor(number, info.codeLength,
                                                       info.descriptionLength);
    spec.indexes = {{16, true}, {16, false},
                    {stringKeyWidth(info.codeLength) + 16, true},
                    {stringKeyWidth(info.descriptionLength) + 16, true}};
    v8::storage::TableLocations locations;
    if (!editor.createTable(spec, &locations, error)) {
        return false;
    }
    if (!addSchemaEntryText(editor, buildExchangePlanTableSchemaEntry(
                                       number, info.codeLength, info.descriptionLength),
                            error)) {
        return false;
    }
    *dbNamesText = appendDbNamesEntryText(
        *dbNamesText, u"{" + planRow.name + u",\"Node\"," + numberText(number) + u"}");
    *dbNamesText = setDbNamesCounters(*dbNamesText, maxNumber,
                                      static_cast<std::uint32_t>(names->size()) + 1);
    const std::vector<std::uint8_t> payload = encodePayload(*dbNamesText);
    if (!editor.setBlob(kParamsTable, dbNamesRecord, u"BINARYDATA",
                        v8::storage::deflateStored(payload), error)) {
        return false;
    }
    (void)rows;
    std::size_t reset = 0;
    if (!resetDerivedCaches(editor, &reset, error)) {
        return false;
    }
    *names = parseDbNameEntries(*dbNamesText);
    *planNumber = number;
    return true;
}

bool readPlanTableNumber(const std::vector<DbNameEntry>& names, const std::u16string& planUuid,
                         std::uint32_t* number) {
    for (const DbNameEntry& entry : names) {
        if (entry.kind == u"Node" && entry.guid == planUuid) {
            *number = entry.number;
            return true;
        }
    }
    return false;
}

}  // namespace

bool addExchangePlanTabularSection(DatabaseEditor& editor,
                                   const ExchangePlanTabularSectionDraft& draft,
                                   ExchangePlanTabularSectionInfo* result,
                                   std::u16string* error) {
    const std::u16string plan = v8::base::trim(draft.plan);
    const std::u16string name = v8::base::trim(draft.name);
    if (!isValidObjectName(name)) {
        setError(error, u"Недопустимое имя табличной части: «" + name + u"»");
        return false;
    }
    if (!applyPendingConfigurationIfAny(editor, error)) {
        return false;
    }
    const Table* config = editor.findTable(kConfigTable);
    if (config == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*config, rows, error)) {
        return false;
    }
    const FileRow* planRow = nullptr;
    std::u16string planText;
    DescriptorSpans spans;
    if (!findExchangePlanFile(rows, plan, &planRow, &planText, &spans, error)) {
        return false;
    }
    std::vector<ValueSpan> sectionItems;
    if (collectPlanCollectionItems(planText, kExchangePlanTabularCollection, &sectionItems)) {
        for (const ValueSpan& item : sectionItems) {
            ExchangePlanTabularSectionInfo existing;
            if (parseExchangePlanTabularItem(
                    std::u16string_view(planText).substr(item.start, item.end - item.start),
                    &existing, nullptr) &&
                v8::base::equalsIgnoreCase(existing.name, name)) {
                setError(error, u"Табличная часть «" + name + u"» уже есть у плана обмена");
                return false;
            }
        }
    }
    std::u16string dbNamesText;
    std::uint32_t dbNamesRecord = 0;
    if (!readDbNames(editor, dbNamesText, dbNamesRecord, error)) {
        return false;
    }
    std::vector<DbNameEntry> names = parseDbNameEntries(dbNamesText);
    std::uint32_t planNumber = 0;
    if (!ensureExchangePlanTable(editor, rows, *planRow, planText, &names, &dbNamesText,
                                 dbNamesRecord, &planNumber, error)) {
        return false;
    }
    std::uint32_t maxNumber = 0;
    for (const DbNameEntry& entry : names) {
        maxNumber = std::max(maxNumber, entry.number);
    }
    const std::uint32_t tableNumber = ++maxNumber;
    const std::uint32_t lineNumber = ++maxNumber;
    const std::u16string uuid = v8::base::Guid::generate().toString();
    const std::u16string item = buildExchangePlanTabularSectionItem(
        uuid, name, v8::base::trim(draft.synonym), draft.comment, {});
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findCollectionByGuid(planText, kExchangePlanTabularCollection, &list, &count,
                              &countSpan)) {
        setError(error, u"В тексте плана обмена нет коллекции табличных частей");
        return false;
    }
    std::u16string updated = planText;
    if (count == 0) {
        updated.replace(list.start, list.end - list.start,
                        u"{" + std::u16string(kExchangePlanTabularCollection) + u",1,\r\n" +
                            item + u"}");
    } else {
        const std::u16string newCount = numberText(count + 1);
        const std::ptrdiff_t delta = static_cast<std::ptrdiff_t>(newCount.size()) -
                                     static_cast<std::ptrdiff_t>(countSpan.end - countSpan.start);
        updated.replace(countSpan.start, countSpan.end - countSpan.start, newCount);
        const std::size_t close = static_cast<std::size_t>(
            static_cast<std::ptrdiff_t>(list.end - 1) + delta);
        updated.insert(close, u",\r\n" + item);
    }
    const std::vector<std::uint8_t> planPayload = encodePayload(updated);
    if (!replaceFileRow(editor, kConfigTable, *planRow, v8::storage::deflateStored(planPayload),
                        planPayload.size(), error)) {
        return false;
    }
    // Физическая таблица и схема — тем же способом, что у ТЧ справочника,
    // но с префиксом `_Node`/`Node` (замер 8.3.27).
    v8::storage::NewTableSpec spec;
    spec.descriptor = buildExchangePlanTabularDescriptor(planNumber, tableNumber, lineNumber, {});
    spec.indexes = {{20, true}};
    v8::storage::TableLocations locations;
    if (!editor.createTable(spec, &locations, error)) {
        return false;
    }
    if (!addSchemaEntryText(editor,
                            buildExchangePlanTabularSchemaEntry(planNumber, tableNumber,
                                                                 lineNumber, {}),
                            error)) {
        return false;
    }
    const std::uint32_t inner = static_cast<std::uint32_t>(names.size()) + 2;
    dbNamesText = appendDbNamesEntryText(
        dbNamesText, u"{" + uuid + u",\"VT\"," + numberText(tableNumber) + u"}");
    dbNamesText = appendDbNamesEntryText(
        dbNamesText, u"{" + uuid + u",\"LineNo\"," + numberText(lineNumber) + u"}");
    dbNamesText = setDbNamesCounters(dbNamesText, maxNumber, inner);
    const std::vector<std::uint8_t> namesPayload = encodePayload(dbNamesText);
    if (!editor.setBlob(kParamsTable, dbNamesRecord, u"BINARYDATA",
                        v8::storage::deflateStored(namesPayload), error)) {
        return false;
    }
    std::size_t reset = 0;
    if (!resetDerivedCaches(editor, &reset, error)) {
        return false;
    }
    if (!commitExchangePlanText(editor, rows, *planRow, updated, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = uuid;
        result->name = name;
        result->synonym = v8::base::trim(draft.synonym);
        result->comment = draft.comment;
        result->tableNumber = tableNumber;
        result->tableName = u"_Node" + numberText(planNumber) + u"_VT" + numberText(tableNumber);
    }
    return true;
}

bool listExchangePlanTabularSections(const std::filesystem::path& databasePath,
                                     std::u16string_view plan,
                                     std::vector<ExchangePlanTabularSectionInfo>* sections,
                                     std::u16string* error) {
    sections->clear();
    const std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    std::vector<FileRow> rows;
    if (currentFileTable(*database, &rows, error) == nullptr) {
        return false;
    }
    const FileRow* planRow = nullptr;
    std::u16string planText;
    DescriptorSpans spans;
    if (!findExchangePlanFile(rows, plan, &planRow, &planText, &spans, error)) {
        return false;
    }
    std::u16string dbNamesText;
    if (!readDbNamesFromDatabase(*database, dbNamesText, error)) {
        return false;
    }
    const std::vector<DbNameEntry> names = parseDbNameEntries(dbNamesText);
    std::uint32_t planNumber = 0;
    bool hasPlanNumber = false;
    for (const DbNameEntry& entry : names) {
        if (entry.kind == u"Node" && entry.guid == planRow->name) {
            planNumber = entry.number;
            hasPlanNumber = true;
            break;
        }
    }
    std::vector<ValueSpan> items;
    if (!collectPlanCollectionItems(planText, kExchangePlanTabularCollection, &items)) {
        return true;
    }
    for (const ValueSpan& item : items) {
        ExchangePlanTabularSectionInfo info;
        if (parseExchangePlanTabularItem(
                std::u16string_view(planText).substr(item.start, item.end - item.start), &info,
                nullptr)) {
            for (const DbNameEntry& entry : names) {
                if (entry.kind == u"VT" && entry.guid == info.uuid) {
                    info.tableNumber = entry.number;
                    if (hasPlanNumber) {
                        info.tableName = u"_Node" + numberText(planNumber) + u"_VT" +
                                         numberText(entry.number);
                    }
                    break;
                }
            }
            sections->push_back(std::move(info));
        }
    }
    return true;
}

bool removeExchangePlanTabularSection(DatabaseEditor& editor, std::u16string_view plan,
                                      std::u16string_view section, std::u16string* error) {
    if (!applyPendingConfigurationIfAny(editor, error)) {
        return false;
    }
    const Table* config = editor.findTable(kConfigTable);
    if (config == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*config, rows, error)) {
        return false;
    }
    const FileRow* planRow = nullptr;
    std::u16string planText;
    DescriptorSpans spans;
    if (!findExchangePlanFile(rows, plan, &planRow, &planText, &spans, error)) {
        return false;
    }
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findCollectionByGuid(planText, kExchangePlanTabularCollection, &list, &count,
                              &countSpan)) {
        setError(error, u"В тексте плана обмена нет коллекции табличных частей");
        return false;
    }
    std::vector<ValueSpan> items;
    collectPlanCollectionItems(planText, kExchangePlanTabularCollection, &items);
    std::optional<ValueSpan> found;
    for (const ValueSpan& item : items) {
        ExchangePlanTabularSectionInfo info;
        if (parseExchangePlanTabularItem(
                std::u16string_view(planText).substr(item.start, item.end - item.start), &info,
                nullptr) &&
            v8::base::equalsIgnoreCase(info.name, section)) {
            found = item;
            break;
        }
    }
    if (!found.has_value()) {
        setError(error, u"Табличная часть «" + std::u16string(section) + u"» не найдена");
        return false;
    }
    const std::u16string updated = eraseCollectionItem(planText, *found, countSpan, count, list.end);
    return commitExchangePlanText(editor, rows, *planRow, updated, error);
}

bool addExchangePlanTabularAttribute(DatabaseEditor& editor, std::u16string_view plan,
                                     std::u16string_view section,
                                     const CatalogAttributeDraft& draft,
                                     AttributeResult* result, std::u16string* error) {
    const std::u16string attributeName = v8::base::trim(draft.name);
    if (!isValidObjectName(attributeName)) {
        setError(error, u"Недопустимое имя реквизита ТЧ: «" + attributeName + u"»");
        return false;
    }
    if (!applyPendingConfigurationIfAny(editor, error)) {
        return false;
    }
    const Table* config = editor.findTable(kConfigTable);
    if (config == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*config, rows, error)) {
        return false;
    }
    const FileRow* planRow = nullptr;
    std::u16string planText;
    DescriptorSpans spans;
    if (!findExchangePlanFile(rows, plan, &planRow, &planText, &spans, error)) {
        return false;
    }
    std::vector<ValueSpan> items;
    collectPlanCollectionItems(planText, kExchangePlanTabularCollection, &items);
    std::optional<ValueSpan> sectionSpan;
    ExchangePlanTabularSectionInfo sectionInfo;
    for (const ValueSpan& item : items) {
        ExchangePlanTabularSectionInfo candidate;
        if (parseExchangePlanTabularItem(
                std::u16string_view(planText).substr(item.start, item.end - item.start),
                &candidate, nullptr) &&
            v8::base::equalsIgnoreCase(candidate.name, section)) {
            sectionSpan = item;
            sectionInfo = std::move(candidate);
            break;
        }
    }
    if (!sectionSpan.has_value()) {
        setError(error, u"Табличная часть «" + std::u16string(section) + u"» не найдена");
        return false;
    }
    for (const AttributeResult& existing : sectionInfo.attributes) {
        if (v8::base::equalsIgnoreCase(existing.name, attributeName)) {
            setError(error, u"Реквизит «" + attributeName + u"» уже есть в табличной части");
            return false;
        }
    }
    AttributeResult attribute;
    attribute.uuid = v8::base::Guid::generate().toString();
    attribute.name = attributeName;
    attribute.synonym = v8::base::trim(draft.synonym);
    if (attribute.synonym.empty()) {
        attribute.synonym = attributeName;
    }
    attribute.comment = draft.comment;
    attribute.kind = draft.kind;
    attribute.length = draft.length;
    attribute.digits = draft.digits;
    attribute.fraction = draft.fraction;
    attribute.typeText = attributeTypeText(attribute.kind, attribute.length, attribute.digits,
                                           attribute.fraction);
    if (attribute.kind == AttributeKind::Reference) {
        if (!resolveReferenceTargets(rows, referenceTargetsOf(draft), &attribute, error)) {
            return false;
        }
    }
    const std::u16string item = buildTabularAttributeItem(attribute);
    const std::u16string sectionText =
        planText.substr(sectionSpan->start, sectionSpan->end - sectionSpan->start);
    ValueSpan attrsList;
    std::uint32_t attrsCount = 0;
    ValueSpan attrsCountSpan;
    if (!findCollectionByGuid(sectionText, kExchangePlanTabularAttributesCollection, &attrsList,
                              &attrsCount, &attrsCountSpan)) {
        setError(error, u"В табличной части нет коллекции реквизитов");
        return false;
    }
    std::u16string updatedSection = sectionText;
    if (attrsCount == 0) {
        updatedSection.replace(attrsList.start, attrsList.end - attrsList.start,
                               u"{" +
                                   std::u16string(kExchangePlanTabularAttributesCollection) +
                                   u",1,\r\n" + item + u"}");
    } else {
        const std::u16string newCount = numberText(attrsCount + 1);
        const std::ptrdiff_t delta = static_cast<std::ptrdiff_t>(newCount.size()) -
                                     static_cast<std::ptrdiff_t>(attrsCountSpan.end -
                                                                 attrsCountSpan.start);
        updatedSection.replace(attrsCountSpan.start, attrsCountSpan.end - attrsCountSpan.start,
                               newCount);
        const std::size_t close = static_cast<std::size_t>(
            static_cast<std::ptrdiff_t>(attrsList.end - 1) + delta);
        updatedSection.insert(close, u",\r\n" + item);
    }
    std::u16string updatedPlan = planText;
    updatedPlan.replace(sectionSpan->start, sectionSpan->end - sectionSpan->start, updatedSection);
    std::u16string dbNamesText;
    std::uint32_t dbNamesRecord = 0;
    if (!readDbNames(editor, dbNamesText, dbNamesRecord, error)) {
        return false;
    }
    std::vector<DbNameEntry> names = parseDbNameEntries(dbNamesText);
    std::uint32_t planNumber = 0;
    if (!ensureExchangePlanTable(editor, rows, *planRow, planText, &names, &dbNamesText,
                                 dbNamesRecord, &planNumber, error)) {
        return false;
    }
    for (const DbNameEntry& entry : names) {
        if (entry.kind == u"VT" && entry.guid == sectionInfo.uuid) {
            sectionInfo.tableNumber = entry.number;
            sectionInfo.tableName = u"_Node" + numberText(planNumber) + u"_VT" +
                                    numberText(entry.number);
            break;
        }
    }
    if (sectionInfo.tableName.empty()) {
        setError(error, u"В DBNames нет таблицы табличной части");
        return false;
    }
    std::uint32_t maxNumber = 0;
    for (const DbNameEntry& entry : names) {
        maxNumber = std::max(maxNumber, entry.number);
    }
    const std::uint32_t fieldNumber = ++maxNumber;
    const std::vector<std::u16string> fieldLines = attributeFieldLines(fieldNumber, attribute);
    if (!editor.addTableFields(sectionInfo.tableName, fieldLines, error)) {
        return false;
    }
    // Схема: имя таблицы в DBSCHEMA — без ведущего подчёркивания.
    std::u16string schemaText;
    std::uint32_t schemaRecord = 0;
    const Table* schema = editor.findTable(u"DBSCHEMA");
    if (schema == nullptr ||
        !readTextRow(*schema, u"SERIALIZEDDATA", false, schemaText, schemaRecord, error)) {
        setError(error, u"В базе нет DBSCHEMA");
        return false;
    }
    // В DBSCHEMA таблица ТЧ называется `VT<NN>`, а не `_NodeNN_VT<NN>`.
    const std::u16string schemaTable = u"VT" + numberText(sectionInfo.tableNumber);
    TableFieldDraft fieldDraft;
    fieldDraft.name = u"Fld" + numberText(fieldNumber);
    fieldDraft.compositeReference = isCompositeReference(attribute);
    switch (attribute.kind) {
    case AttributeKind::Number:
        fieldDraft.type = u'N';
        fieldDraft.digits = attribute.digits;
        fieldDraft.fraction = attribute.fraction;
        break;
    case AttributeKind::Date:
        fieldDraft.type = u'D';
        break;
    case AttributeKind::Boolean:
        fieldDraft.type = u'B';
        break;
    case AttributeKind::Reference:
        fieldDraft.type = u'R';
        fieldDraft.referenceTable = attribute.referenceTable;
        break;
    case AttributeKind::String:
    default:
        fieldDraft.type = u'S';
        fieldDraft.length = attribute.length;
        break;
    }
    const std::optional<std::u16string> updatedSchema =
        addSchemaFieldByName(schemaText, schemaTable, fieldDraft, error);
    if (!updatedSchema.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> schemaPayload = encodePayload(*updatedSchema);
    if (!editor.setBlob(u"DBSCHEMA", schemaRecord, u"SERIALIZEDDATA", schemaPayload, error)) {
        return false;
    }
    dbNamesText = appendDbNamesEntryText(
        dbNamesText, u"{" + attribute.uuid + u",\"Fld\"," + numberText(fieldNumber) + u"}");
    dbNamesText = setDbNamesCounters(dbNamesText, maxNumber, static_cast<std::uint32_t>(names.size()) + 1);
    const std::vector<std::uint8_t> namesPayload = encodePayload(dbNamesText);
    if (!editor.setBlob(kParamsTable, dbNamesRecord, u"BINARYDATA",
                        v8::storage::deflateStored(namesPayload), error)) {
        return false;
    }
    std::size_t reset = 0;
    if (!resetDerivedCaches(editor, &reset, error) ||
        !commitExchangePlanText(editor, rows, *planRow, updatedPlan, error)) {
        return false;
    }
    if (result != nullptr) {
        *result = std::move(attribute);
    }
    return true;
}

bool removeExchangePlanTabularAttribute(DatabaseEditor& editor, std::u16string_view plan,
                                        std::u16string_view section,
                                        std::u16string_view attributeName,
                                        std::u16string* error) {
    if (!applyPendingConfigurationIfAny(editor, error)) {
        return false;
    }
    const Table* config = editor.findTable(kConfigTable);
    if (config == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*config, rows, error)) {
        return false;
    }
    const FileRow* planRow = nullptr;
    std::u16string planText;
    DescriptorSpans spans;
    if (!findExchangePlanFile(rows, plan, &planRow, &planText, &spans, error)) {
        return false;
    }
    std::vector<ValueSpan> items;
    collectPlanCollectionItems(planText, kExchangePlanTabularCollection, &items);
    std::optional<ValueSpan> sectionSpan;
    ExchangePlanTabularSectionInfo sectionInfo;
    for (const ValueSpan& item : items) {
        ExchangePlanTabularSectionInfo candidate;
        if (parseExchangePlanTabularItem(
                std::u16string_view(planText).substr(item.start, item.end - item.start),
                &candidate, nullptr) &&
            v8::base::equalsIgnoreCase(candidate.name, section)) {
            sectionSpan = item;
            sectionInfo = std::move(candidate);
            break;
        }
    }
    if (!sectionSpan.has_value()) {
        setError(error, u"Табличная часть «" + std::u16string(section) + u"» не найдена");
        return false;
    }
    const std::u16string sectionText =
        planText.substr(sectionSpan->start, sectionSpan->end - sectionSpan->start);
    ValueSpan attrsList;
    std::uint32_t attrsCount = 0;
    ValueSpan attrsCountSpan;
    if (!findCollectionByGuid(sectionText, kExchangePlanTabularAttributesCollection, &attrsList,
                              &attrsCount, &attrsCountSpan)) {
        setError(error, u"В табличной части нет коллекции реквизитов");
        return false;
    }
    std::vector<ValueSpan> attrItems;
    collectPlanCollectionItems(sectionText, kExchangePlanTabularAttributesCollection, &attrItems);
    std::optional<ValueSpan> found;
    AttributeResult foundAttribute;
    for (const ValueSpan& item : attrItems) {
        AttributeResult candidate;
        if (parseTabularAttribute(std::u16string_view(sectionText).substr(item.start,
                                                                          item.end - item.start),
                                  &candidate) &&
            v8::base::equalsIgnoreCase(candidate.name, attributeName)) {
            found = item;
            foundAttribute = std::move(candidate);
            break;
        }
    }
    if (!found.has_value()) {
        setError(error, u"Реквизит «" + std::u16string(attributeName) + u"» не найден");
        return false;
    }
    const std::u16string updatedSection =
        eraseCollectionItem(sectionText, *found, attrsCountSpan, attrsCount, attrsList.end);
    std::u16string updatedPlan = planText;
    updatedPlan.replace(sectionSpan->start, sectionSpan->end - sectionSpan->start,
                        updatedSection);
    const DbNameEntry* fieldEntry = nullptr;
    std::u16string dbNamesText;
    std::uint32_t dbNamesRecord = 0;
    if (!readDbNames(editor, dbNamesText, dbNamesRecord, error)) {
        return false;
    }
    const std::vector<DbNameEntry> names = parseDbNameEntries(dbNamesText);
    std::uint32_t planNumber = 0;
    if (!readPlanTableNumber(names, planRow->name, &planNumber)) {
        setError(error, u"В DBNames нет таблицы плана обмена");
        return false;
    }
    for (const DbNameEntry& entry : names) {
        if (entry.kind == u"VT" && entry.guid == sectionInfo.uuid) {
            sectionInfo.tableNumber = entry.number;
            sectionInfo.tableName = u"_Node" + numberText(planNumber) + u"_VT" +
                                    numberText(entry.number);
            break;
        }
    }
    for (const DbNameEntry& entry : names) {
        if (entry.kind == u"Fld" && entry.guid == foundAttribute.uuid) {
            fieldEntry = &entry;
            break;
        }
    }
    if (fieldEntry != nullptr) {
        const std::u16string fieldName =
            attributeFieldName(fieldEntry->number, foundAttribute.kind);
        if (!editor.removeTableFields(sectionInfo.tableName, {fieldName}, error)) {
            return false;
        }
        std::u16string schemaText;
        std::uint32_t schemaRecord = 0;
        const Table* schema = editor.findTable(u"DBSCHEMA");
        if (schema == nullptr ||
            !readTextRow(*schema, u"SERIALIZEDDATA", false, schemaText, schemaRecord, error)) {
            return false;
        }
        const std::u16string schemaTable = u"VT" + numberText(sectionInfo.tableNumber);
        const std::optional<std::u16string> updatedSchema = removeSchemaFieldByName(
            schemaText, schemaTable, u"Fld" + numberText(fieldEntry->number), error);
        if (!updatedSchema.has_value()) {
            return false;
        }
        const std::vector<std::uint8_t> schemaPayload = encodePayload(*updatedSchema);
        if (!editor.setBlob(u"DBSCHEMA", schemaRecord, u"SERIALIZEDDATA", schemaPayload, error)) {
            return false;
        }
    }
    std::size_t reset = 0;
    if (!resetDerivedCaches(editor, &reset, error) ||
        !commitExchangePlanText(editor, rows, *planRow, updatedPlan, error)) {
        return false;
    }
    return true;
}
