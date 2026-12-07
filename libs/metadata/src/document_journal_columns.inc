namespace {

/// Графы журнала документов: коллекция `5aee69df-…` в хвосте описателя.
/// Элемент — `{{4,{3,<общие поля>},{0,N,<ссылки>},<индекс>},0}`; ссылка —
/// та же `MDObjectRef`, что у регистрируемых документов, но ведёт на реквизит
/// документа (`Document.<имя>.Attribute.<имя>`), а платформа пишет его UUID
/// (замер 8.3.27, ADR-0117).
constexpr std::u16string_view kDocumentJournalColumnsCollection =
    u"5aee69df-0513-4c6c-9815-103102471712";

/// Тип `MDObjectRef` в ссылках графы — тот же, что у состава журнала.
constexpr std::u16string_view kDocumentJournalReferenceType =
    u"157fa490-4ce9-11d4-9415-008048da11f9";

/// Порождаемый тип журнала в заголовке описателя — число `26`.
constexpr std::u16string_view kDocumentJournalHeaderMarker = u"26";

/// Описатель журнала: `{1,{26,…},4,<макеты>,<графы>,<команды>,<формы>}`.
bool isDocumentJournalText(std::u16string_view text) {
    cf::TextNode root;
    if (!cf::parseText(text, root, nullptr) || root.children.size() < 2) {
        return false;
    }
    const cf::TextNode& header = root.children[1];
    if (!header.isList() || header.children.empty()) {
        return false;
    }
    return header.children[0].scalar() == kDocumentJournalHeaderMarker;
}

bool findDocumentJournalFile(const std::vector<FileRow>& rows, std::u16string_view journal,
                             const FileRow** objectRow, std::u16string* objectText,
                             DescriptorSpans* spans, std::u16string* error) {
    for (const FileRow& row : rows) {
        if (row.name == kVersionsFile || row.name == kRootFile) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row.stored, nullptr);
        if (!text.has_value() || !isDocumentJournalText(*text)) {
            continue;
        }
        DescriptorSpans candidate;
        if (!locateDescriptor(*text, row.name, candidate, nullptr)) {
            continue;
        }
        if (!v8::base::equalsIgnoreCase(candidate.name, journal) &&
            !v8::base::equalsIgnoreCase(row.name, journal)) {
            continue;
        }
        *objectRow = &row;
        *objectText = *text;
        *spans = std::move(candidate);
        return true;
    }
    setError(error, u"Журнал документов «" + std::u16string(journal) +
                        u"» не найден в конфигурации");
    return false;
}

/// Заголовок журнала `{26,…}` из разобранного текста описателя.
const cf::TextNode* documentJournalHeader(const cf::TextNode& root) {
    if (root.children.size() < 2) {
        return nullptr;
    }
    const cf::TextNode& header = root.children[1];
    if (!header.isList() || header.children.empty() ||
        header.children[0].scalar() != kDocumentJournalHeaderMarker) {
        return nullptr;
    }
    return &header;
}

/// UUID зарегистрированных документов из заголовка: список `{0,N,{"#",…,{1,<uuid>}},…}`.
std::vector<std::u16string> journalDocumentUuids(const cf::TextNode& header) {
    std::vector<std::u16string> uuids;
    if (header.children.size() <= 6) {
        return uuids;
    }
    const cf::TextNode& documents = header.children[6];
    if (!documents.isList()) {
        return uuids;
    }
    for (std::size_t i = 2; i < documents.children.size(); ++i) {
        const cf::TextNode& item = documents.children[i];
        if (!item.isList() || item.children.size() < 3) {
            continue;
        }
        const cf::TextNode& reference = item.children[2];
        if (!reference.isList() || reference.children.size() < 2) {
            continue;
        }
        const std::u16string uuid = reference.children[1].scalar();
        if (!uuid.empty()) {
            uuids.push_back(uuid);
        }
    }
    return uuids;
}

/// UUID реквизитов из списка ссылок `{0,N,{"#",…,{1,<uuid>}},…}`.
std::vector<std::u16string> journalColumnReferenceUuids(const cf::TextNode& wrapper) {
    std::vector<std::u16string> uuids;
    if (wrapper.children.size() < 3) {
        return uuids;
    }
    const cf::TextNode& references = wrapper.children[2];
    if (!references.isList()) {
        return uuids;
    }
    for (std::size_t i = 2; i < references.children.size(); ++i) {
        const cf::TextNode& item = references.children[i];
        if (!item.isList() || item.children.size() < 3) {
            continue;
        }
        const cf::TextNode& reference = item.children[2];
        if (!reference.isList() || reference.children.size() < 2) {
            continue;
        }
        const std::u16string uuid = reference.children[1].scalar();
        if (!uuid.empty()) {
            uuids.push_back(uuid);
        }
    }
    return uuids;
}

/// Разбор одного элемента коллекции граф.
bool parseDocumentJournalColumnItem(std::u16string_view item, DocumentJournalColumnInfo* out) {
    cf::TextNode root;
    if (!cf::parseText(item, root, nullptr) || !root.isList() || root.children.empty()) {
        return false;
    }
    const cf::TextNode& wrapper = root.children[0];
    if (!wrapper.isList() || wrapper.children.size() < 3) {
        return false;
    }
    const cf::TextNode& common = wrapper.children[1];
    if (!common.isList() || common.children.size() < 5) {
        return false;
    }
    const cf::TextNode& id = common.children[1];
    if (!id.isList() || id.children.size() < 3) {
        return false;
    }
    DocumentJournalColumnInfo column;
    column.uuid = id.children[2].scalar();
    column.name = common.children[2].scalar();
    const cf::TextNode& synonym = common.children[3];
    if (synonym.isList()) {
        for (const cf::TextNode& part : synonym.children) {
            if (part.isString() && part.value != u"ru") {
                column.synonym = part.value;
            }
        }
    }
    column.comment = common.children[4].scalar();
    if (!wrapper.children[3].isList()) {
        column.indexed = wrapper.children[3].scalar() == u"1";
    }
    column.references = journalColumnReferenceUuids(wrapper);
    if (column.uuid.empty()) {
        return false;
    }
    *out = std::move(column);
    return true;
}

/// Обратный текст элемента: общие поля, ссылки и признак индекса.
std::u16string buildDocumentJournalColumnItem(const DocumentJournalColumnInfo& column) {
    std::u16string item = u"{\r\n{4,\r\n{3,\r\n{1,0,";
    item += column.uuid;
    item += u"},";
    item += quoteString(column.name);
    item += u",\r\n";
    item += localizedList(column.synonym);
    item += u",";
    item += quoteString(column.comment);
    item += u",0,0,00000000-0000-0000-0000-000000000000,0},\r\n{0,";
    item += numberText(column.references.size());
    for (const std::u16string& reference : column.references) {
        item += u",\r\n{\"#\",";
        item += kDocumentJournalReferenceType;
        item += u",\r\n{1,";
        item += reference;
        item += u"}\r\n}";
    }
    item += u"},\r\n";
    item += column.indexed ? u"1" : u"0";
    item += u"},0}";
    return item;
}

/// Границы узла `{<uuid>,…}` в тексте описателя: от открывающей скобки до
/// закрывающей; nullptr — узел не найден.
bool findDocumentJournalCollectionNode(std::u16string_view text, std::size_t* start,
                                       std::size_t* end) {
    const std::u16string marker = u"{" + std::u16string(kDocumentJournalColumnsCollection) + u",";
    const std::size_t open = text.find(marker);
    if (open == std::u16string_view::npos) {
        return false;
    }
    std::size_t depth = 0;
    for (std::size_t i = open; i < text.size(); ++i) {
        const char16_t ch = text[i];
        if (ch == u'"') {
            ++i;
            while (i < text.size()) {
                if (text[i] == u'"') {
                    if (i + 1 < text.size() && text[i + 1] == u'"') {
                        i += 2;
                        continue;
                    }
                    break;
                }
                ++i;
            }
            continue;
        }
        if (ch == u'{') {
            ++depth;
            continue;
        }
        if (ch == u'}') {
            if (depth == 0) {
                return false;
            }
            --depth;
            if (depth == 0) {
                *start = open;
                *end = i + 1;
                return true;
            }
        }
    }
    return false;
}

/// Элементы коллекции граф в порядке текста.
bool collectDocumentJournalColumnItems(std::u16string_view text, std::vector<ValueSpan>* items) {
    return collectAttributeItemsWith(text, kDocumentJournalColumnsCollection, items);
}

/// Текст коллекции заново из готовых элементов.
std::u16string renderDocumentJournalCollection(const std::vector<std::u16string>& items) {
    std::u16string text = u"{" + std::u16string(kDocumentJournalColumnsCollection) + u"," +
                          numberText(items.size());
    for (const std::u16string& item : items) {
        text += u",\r\n" + item;
    }
    text += u"}";
    return text;
}

/// Заменяет узел коллекции граф на новый: `text` переписывается точечно, иначе
/// правка стёрла бы CRLF остальных файлов описателя.
bool replaceDocumentJournalCollection(std::u16string* text,
                                      const std::vector<std::u16string>& items) {
    std::size_t start = 0;
    std::size_t end = 0;
    if (!findDocumentJournalCollectionNode(*text, &start, &end)) {
        return false;
    }
    text->replace(start, end - start, renderDocumentJournalCollection(items));
    return true;
}

/// Реквизит документа по UUID: перебираются все документы конфигурации, потому
/// что графа хранит только UUID реквизита, а не путь.
struct FoundDocumentAttribute {
    AttributeResult attribute;
    std::u16string documentName;
    std::u16string documentUuid;
};

bool findDocumentAttributeByUuid(const std::vector<FileRow>& rows, std::u16string_view uuid,
                                 FoundDocumentAttribute* found) {
    for (const FileRow& row : rows) {
        if (row.name == kVersionsFile || row.name == kRootFile) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row.stored, nullptr);
        if (!text.has_value() || !isDocumentText(*text)) {
            continue;
        }
        std::vector<ValueSpan> items;
        if (!collectDocumentAttributeItems(*text, &items)) {
            continue;
        }
        for (const ValueSpan& item : items) {
            AttributeResult attribute;
            if (!parseAttributeItem(
                    std::u16string_view(*text).substr(item.start, item.end - item.start),
                    &attribute)) {
                continue;
            }
            if (attribute.uuid != uuid) {
                continue;
            }
            DescriptorSpans spans;
            if (!locateDescriptor(*text, row.name, spans, nullptr)) {
                continue;
            }
            found->attribute = std::move(attribute);
            found->documentName = spans.name;
            found->documentUuid = row.name;
            return true;
        }
    }
    return false;
}

/// Путь цели `Document.<имя>.Attribute.<имя>`: имя документа и реквизита.
bool splitJournalColumnReference(std::u16string_view path, std::u16string* document,
                                 std::u16string* attribute, std::u16string* error) {
    std::vector<std::u16string> parts;
    std::size_t start = 0;
    while (start <= path.size()) {
        const std::size_t dot = path.find(u'.', start);
        if (dot == std::u16string_view::npos) {
            parts.push_back(v8::base::trim(std::u16string(path.substr(start))));
            break;
        }
        parts.push_back(v8::base::trim(std::u16string(path.substr(start, dot - start))));
        start = dot + 1;
    }
    if (parts.size() == 4 && v8::base::equalsIgnoreCase(parts[0], u"Document") &&
        v8::base::equalsIgnoreCase(parts[2], u"Attribute")) {
        *document = parts[1];
        *attribute = parts[3];
        return true;
    }
    setError(error, u"Ссылка «" + std::u16string(path) +
                        u"»: укажите реквизит документа путём "
                        u"Document.<имя>.Attribute.<имя>");
    return false;
}

/// Разрешает пути целей в UUID реквизитов: документ обязан быть зарегистрирован
/// в журнале, иначе платформа не примет графу.
bool resolveDocumentJournalColumnReferences(const std::vector<FileRow>& rows,
                                            const std::vector<std::u16string>& documents,
                                            const std::vector<std::u16string>& references,
                                            std::vector<std::u16string>* uuids,
                                            std::u16string* error) {
    uuids->clear();
    if (references.empty()) {
        setError(error, u"У графы нет ссылок: укажите хотя бы один реквизит документа");
        return false;
    }
    for (const std::u16string& path : references) {
        std::u16string document;
        std::u16string attribute;
        if (!splitJournalColumnReference(path, &document, &attribute, error)) {
            return false;
        }
        const FileRow* documentRow = nullptr;
        std::u16string documentText;
        DescriptorSpans spans;
        if (!findDocumentFile(rows, document, &documentRow, &documentText, &spans, error)) {
            return false;
        }
        const bool registered =
            std::any_of(documents.begin(), documents.end(),
                        [&](const std::u16string& candidate) { return candidate == documentRow->name; });
        if (!registered) {
            setError(error, u"Документ «" + spans.name +
                                u"» не зарегистрирован в журнале: графа может ссылаться "
                                u"только на реквизиты его документов");
            return false;
        }
        std::vector<ValueSpan> items;
        if (!collectDocumentAttributeItems(documentText, &items)) {
            setError(error, u"Коллекция реквизитов документа «" + spans.name + u"» не опознана");
            return false;
        }
        bool found = false;
        for (const ValueSpan& item : items) {
            AttributeResult parsed;
            if (!parseAttributeItem(
                    std::u16string_view(documentText).substr(item.start, item.end - item.start),
                    &parsed)) {
                continue;
            }
            if (!v8::base::equalsIgnoreCase(parsed.name, attribute)) {
                continue;
            }
            if (std::find(uuids->begin(), uuids->end(), parsed.uuid) != uuids->end()) {
                setError(error, u"Реквизит «" + path + u"» указан дважды");
                return false;
            }
            uuids->push_back(parsed.uuid);
            found = true;
            break;
        }
        if (!found) {
            setError(error, u"У документа «" + spans.name + u"» нет реквизита «" + attribute +
                                u"»");
            return false;
        }
    }
    return true;
}

/// Соответствие «uuid ссылочного типа» → «имя таблицы типа в `DBSCHEMA`»:
/// справочник `Reference<NN>`, документ `Document<NN>`.
std::map<std::u16string, std::u16string> documentJournalReferenceTables(
    const std::vector<FileRow>& rows, const std::vector<DbNameEntry>& names) {
    std::map<std::u16string, std::u16string> tables;
    for (const FileRow& row : rows) {
        const DbNameEntry* reference = nullptr;
        for (const DbNameEntry& entry : names) {
            if ((entry.kind == u"Reference" || entry.kind == u"Document") &&
                entry.guid == row.name) {
                reference = &entry;
                break;
            }
        }
        if (reference == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row.stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        std::u16string typeUuid;
        if (!referenceTypeUuidOf(*text, &typeUuid)) {
            continue;
        }
        tables[typeUuid] =
            (reference->kind == u"Document" ? u"Document" : u"Reference") +
            numberText(reference->number);
    }
    return tables;
}

/// Тип поля графы по её целям: все реквизиты обязаны иметь один тип, а тип
/// ссылки — имя таблицы цели в `DBSCHEMA`.
bool documentJournalColumnType(
    const std::vector<FileRow>& rows,
    const std::map<std::u16string, std::u16string>& referenceTables,
    const std::vector<std::u16string>& references, AttributeResult* type,
    std::u16string* error) {
    if (references.empty()) {
        setError(error, u"У графы нет ссылок");
        return false;
    }
    bool first = true;
    AttributeResult base;
    for (const std::u16string& uuid : references) {
        FoundDocumentAttribute found;
        if (!findDocumentAttributeByUuid(rows, uuid, &found)) {
            setError(error, u"Реквизит с UUID " + uuid +
                                u" не найден: графа ссылается на удалённый реквизит");
            return false;
        }
        AttributeResult attribute = found.attribute;
        if (attribute.kind == AttributeKind::Reference) {
            if (attribute.referenceTypeUuids.size() > 1) {
                setError(error, u"Реквизит «" + found.documentName + u"." +
                                    attribute.name +
                                    u"» составного типа: графа поддерживает только "
                                    u"одинарные ссылки");
                return false;
            }
            const auto table = referenceTables.find(attribute.referenceTypeUuid);
            if (table == referenceTables.end()) {
                setError(error, u"Реквизит «" + found.documentName + u"." + attribute.name +
                                    u"» ссылается на перечисление: графа на такой реквизит "
                                    u"пока не пишется");
                return false;
            }
            attribute.referenceTable = table->second;
        }
        if (first) {
            base = std::move(attribute);
            first = false;
            continue;
        }
        if (base.kind != attribute.kind || base.length != attribute.length ||
            base.digits != attribute.digits || base.fraction != attribute.fraction ||
            base.referenceTable != attribute.referenceTable) {
            setError(error, u"Реквизиты одной графы обязаны иметь одинаковый тип: «" +
                                found.documentName + u"." + attribute.name +
                                u"» не совпадает с остальными");
            return false;
        }
    }
    *type = std::move(base);
    return true;
}

/// Путь цели для показа: `Document.<имя>.Attribute.<имя>`.
std::u16string journalColumnReferencePath(const std::vector<FileRow>& rows,
                                          std::u16string_view uuid) {
    FoundDocumentAttribute found;
    if (!findDocumentAttributeByUuid(rows, uuid, &found)) {
        return std::u16string(uuid);
    }
    return u"Document." + found.documentName + u".Attribute." + found.attribute.name;
}

bool writeDocumentJournalText(DatabaseEditor& editor, const FileRow& row,
                              const std::vector<FileRow>& rows, const std::u16string& updated,
                              std::u16string* error) {
    const std::vector<std::uint8_t> payload = encodePayload(updated);
    if (!replaceFileRow(editor, kStagedTable, row, v8::storage::deflateStored(payload),
                        payload.size(), error)) {
        return false;
    }
    return bumpStagedVersions(editor, rows, row.name, error);
}

/// Проверка зарезервированных имён и занятости: пишет ошибку и возвращает
/// false, если имя не годится; общая часть создания и правки.
bool checkDocumentJournalColumnName(const std::vector<std::u16string>& columns,
                                    std::u16string_view name, std::u16string* error) {
    if (!isValidObjectName(name)) {
        setError(error, u"Недопустимое имя графы: «" + std::u16string(name) + u"»");
        return false;
    }
    for (const std::u16string& existing : columns) {
        if (v8::base::equalsIgnoreCase(existing, name)) {
            setError(error, u"Графа «" + std::u16string(name) + u"» уже есть у журнала");
            return false;
        }
    }
    return true;
}

/// Подготовка: тексты журнала, элементы коллекции граф и заголовок.
struct JournalColumnContext {
    const FileRow* row = nullptr;
    std::u16string text;
    DescriptorSpans spans;
    std::vector<std::u16string> items;
    std::vector<std::u16string> names;
    std::vector<std::u16string> documents;
};

bool loadDocumentJournalColumns(const std::vector<FileRow>& rows, std::u16string_view journal,
                                JournalColumnContext* context, std::u16string* error) {
    if (!findDocumentJournalFile(rows, journal, &context->row, &context->text, &context->spans,
                                 error)) {
        return false;
    }
    std::vector<ValueSpan> spans;
    if (!collectDocumentJournalColumnItems(context->text, &spans)) {
        setError(error, u"Коллекция граф журнала «" + context->spans.name + u"» не опознана");
        return false;
    }
    for (const ValueSpan& span : spans) {
        context->items.push_back(
            context->text.substr(span.start, span.end - span.start));
        DocumentJournalColumnInfo info;
        if (parseDocumentJournalColumnItem(context->items.back(), &info)) {
            context->names.push_back(info.name);
        }
    }
    cf::TextNode root;
    if (!cf::parseText(context->text, root, nullptr)) {
        setError(error, u"Описатель журнала «" + context->spans.name + u"» не разобран");
        return false;
    }
    const cf::TextNode* header = documentJournalHeader(root);
    if (header == nullptr) {
        setError(error, u"Заголовок журнала «" + context->spans.name + u"» не опознан");
        return false;
    }
    context->documents = journalDocumentUuids(*header);
    return true;
}

} // namespace

bool listDocumentJournalColumns(const std::filesystem::path& databasePath,
                                std::u16string_view journal,
                                std::vector<DocumentJournalColumnInfo>* columns,
                                std::u16string* error) {
    columns->clear();
    const std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    std::vector<FileRow> rows;
    if (currentFileTable(*database, &rows, error) == nullptr) {
        return false;
    }
    JournalColumnContext context;
    // Чтение не требует ни `CONFIGSAVE`, ни `DBNames`: достаточно описателя.
    if (!loadDocumentJournalColumns(rows, journal, &context, error)) {
        return false;
    }
    for (const std::u16string& item : context.items) {
        DocumentJournalColumnInfo info;
        if (!parseDocumentJournalColumnItem(item, &info)) {
            continue;
        }
        std::vector<std::u16string> paths;
        for (const std::u16string& uuid : info.references) {
            paths.push_back(journalColumnReferencePath(rows, uuid));
        }
        info.references = std::move(paths);
        columns->push_back(std::move(info));
    }
    return true;
}

bool addDocumentJournalColumn(v8::storage::DatabaseEditor& editor,
                              const DocumentJournalColumnDraft& draft,
                              DocumentJournalColumnInfo* result, std::u16string* error) {
    const std::u16string journal = v8::base::trim(draft.journal);
    const std::u16string name = v8::base::trim(draft.name);
    if (journal.empty()) {
        setError(error, u"Не указано имя журнала");
        return false;
    }
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    JournalColumnContext context;
    if (!loadDocumentJournalColumns(rows, journal, &context, error)) {
        return false;
    }
    if (!checkDocumentJournalColumnName(context.names, name, error)) {
        return false;
    }
    std::vector<std::u16string> referenceUuids;
    if (!resolveDocumentJournalColumnReferences(rows, context.documents, draft.references,
                                                &referenceUuids, error)) {
        return false;
    }
    std::u16string dbNamesText;
    std::uint32_t dbNamesRecord = 0;
    if (!readDbNames(editor, dbNamesText, dbNamesRecord, error)) {
        return false;
    }
    const std::map<std::u16string, std::u16string> referenceTables =
        documentJournalReferenceTables(rows, parseDbNameEntries(dbNamesText));
    AttributeResult type;
    if (!documentJournalColumnType(rows, referenceTables, referenceUuids, &type, error)) {
        return false;
    }
    DocumentJournalColumnInfo column;
    column.uuid = v8::base::Guid::generate().toString();
    column.name = name;
    column.synonym = v8::base::trim(draft.synonym);
    column.comment = draft.comment;
    column.references = referenceUuids;
    std::vector<std::u16string> items = context.items;
    items.push_back(buildDocumentJournalColumnItem(column));
    std::u16string updated = context.text;
    if (!replaceDocumentJournalCollection(&updated, items)) {
        setError(error, u"Коллекция граф журнала «" + context.spans.name + u"» не опознана");
        return false;
    }
    if (!writeDocumentJournalText(editor, *context.row, rows, updated, error)) {
        return false;
    }
    if (result != nullptr) {
        DocumentJournalColumnInfo shown = column;
        shown.references.clear();
        for (const std::u16string& uuid : referenceUuids) {
            shown.references.push_back(journalColumnReferencePath(rows, uuid));
        }
        *result = std::move(shown);
    }
    return applyStagedConfiguration(editor, nullptr, error);
}

bool updateDocumentJournalColumn(v8::storage::DatabaseEditor& editor,
                                 const DocumentJournalColumnUpdate& update,
                                 DocumentJournalColumnInfo* result, std::u16string* error) {
    const std::u16string journal = v8::base::trim(update.journal);
    const std::u16string name = v8::base::trim(update.name);
    if (journal.empty() || name.empty()) {
        setError(error, u"Не указаны журнал и имя графы");
        return false;
    }
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    JournalColumnContext context;
    if (!loadDocumentJournalColumns(rows, journal, &context, error)) {
        return false;
    }
    std::size_t index = context.items.size();
    DocumentJournalColumnInfo column;
    for (std::size_t i = 0; i < context.items.size(); ++i) {
        DocumentJournalColumnInfo candidate;
        if (parseDocumentJournalColumnItem(context.items[i], &candidate) &&
            v8::base::equalsIgnoreCase(candidate.name, name)) {
            column = std::move(candidate);
            index = i;
            break;
        }
    }
    if (index == context.items.size()) {
        setError(error, u"У журнала «" + context.spans.name + u"» нет графы «" + name + u"»");
        return false;
    }
    if (column.indexed) {
        setError(error, u"Графа «" + name +
                            u"» индексируемая: такие графы правятся платформой 1С "
                            u"(перестройка индекса пока не поддержана)");
        return false;
    }
    if (update.newName.has_value()) {
        const std::u16string newName = v8::base::trim(*update.newName);
        std::vector<std::u16string> others;
        for (const std::u16string& existing : context.names) {
            if (!v8::base::equalsIgnoreCase(existing, name)) {
                others.push_back(existing);
            }
        }
        if (!checkDocumentJournalColumnName(others, newName, error)) {
            return false;
        }
        column.name = newName;
    }
    if (update.synonym.has_value()) {
        column.synonym = v8::base::trim(*update.synonym);
    }
    if (update.comment.has_value()) {
        column.comment = *update.comment;
    }
    if (update.references.has_value()) {
        std::vector<std::u16string> referenceUuids;
        if (!resolveDocumentJournalColumnReferences(rows, context.documents, *update.references,
                                                    &referenceUuids, error)) {
            return false;
        }
        column.references = std::move(referenceUuids);
    }
    std::u16string dbNamesText;
    std::uint32_t dbNamesRecord = 0;
    if (!readDbNames(editor, dbNamesText, dbNamesRecord, error)) {
        return false;
    }
    const std::map<std::u16string, std::u16string> referenceTables =
        documentJournalReferenceTables(rows, parseDbNameEntries(dbNamesText));
    AttributeResult type;
    if (!documentJournalColumnType(rows, referenceTables, column.references, &type, error)) {
        return false;
    }
    std::vector<std::u16string> items = context.items;
    items[index] = buildDocumentJournalColumnItem(column);
    std::u16string updated = context.text;
    if (!replaceDocumentJournalCollection(&updated, items)) {
        setError(error, u"Коллекция граф журнала «" + context.spans.name + u"» не опознана");
        return false;
    }
    if (!writeDocumentJournalText(editor, *context.row, rows, updated, error)) {
        return false;
    }
    if (result != nullptr) {
        DocumentJournalColumnInfo shown = column;
        shown.references.clear();
        for (const std::u16string& uuid : column.references) {
            shown.references.push_back(journalColumnReferencePath(rows, uuid));
        }
        *result = std::move(shown);
    }
    return applyStagedConfiguration(editor, nullptr, error);
}

bool removeDocumentJournalColumn(v8::storage::DatabaseEditor& editor,
                                 std::u16string_view journal,
                                 std::u16string_view columnName, std::u16string* error) {
    const std::u16string name = v8::base::trim(std::u16string(columnName));
    if (name.empty()) {
        setError(error, u"Не указано имя графы");
        return false;
    }
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    JournalColumnContext context;
    if (!loadDocumentJournalColumns(rows, journal, &context, error)) {
        return false;
    }
    std::vector<std::u16string> items;
    bool found = false;
    for (const std::u16string& item : context.items) {
        DocumentJournalColumnInfo candidate;
        if (parseDocumentJournalColumnItem(item, &candidate) &&
            v8::base::equalsIgnoreCase(candidate.name, name)) {
            if (candidate.indexed) {
                setError(error, u"Графа «" + name +
                                    u"» индексируемая: такие графы удаляются платформой 1С "
                                    u"(перестройка индекса пока не поддержана)");
                return false;
            }
            found = true;
            continue;
        }
        items.push_back(item);
    }
    if (!found) {
        setError(error, u"У журнала «" + context.spans.name + u"» нет графы «" + name + u"»");
        return false;
    }
    std::u16string updated = context.text;
    if (!replaceDocumentJournalCollection(&updated, items)) {
        setError(error, u"Коллекция граф журнала «" + context.spans.name + u"» не опознана");
        return false;
    }
    if (!writeDocumentJournalText(editor, *context.row, rows, updated, error)) {
        return false;
    }
    return applyStagedConfiguration(editor, nullptr, error);
}

namespace {

/// Применение граф журнала: поле `_DocumentJournal<NN>._FLD<n>` и запись
/// `Fld<n>` в `DBSCHEMA` добавляются и убираются по описателю, как у
/// реквизитов документа (ADR-0115, ADR-0117).  Индексируемые графы требуют
/// перестройки индекса, поэтому применение их отклоняет.
bool applyDocumentJournalColumnChanges(
    DatabaseEditor& editor,
    const std::vector<FileRow>& stagedRows, const std::vector<FileRow>& appliedRows,
    const std::map<std::u16string, std::u16string>& referenceTables,
    std::vector<DbNameEntry>& names, std::u16string& dbNamesText, std::uint32_t dbNamesRecord,
    std::u16string& schemaText, std::uint32_t schemaRecord, std::uint32_t* maxField,
    std::size_t* added, std::size_t* removed, std::u16string* error) {
    (void)dbNamesRecord;
    (void)schemaRecord;
    const auto withReference = [&](AttributeResult attribute) {
        if (attribute.kind == AttributeKind::Reference && attribute.referenceTable.empty()) {
            const auto found = referenceTables.find(attribute.referenceTypeUuid);
            if (found != referenceTables.end()) {
                attribute.referenceTable = found->second;
            }
        }
        return attribute;
    };
    for (const FileRow& staged : stagedRows) {
        const DbNameEntry* journal = nullptr;
        for (const DbNameEntry& entry : names) {
            if (entry.guid == staged.name && entry.kind == u"DocumentJournal") {
                journal = &entry;
                break;
            }
        }
        if (journal == nullptr) {
            continue;
        }
        const FileRow* applied = findFile(appliedRows, staged.name);
        if (applied == nullptr || applied->stored == staged.stored) {
            continue;
        }
        const std::optional<std::u16string> stagedText = decodePayload(staged.stored, error);
        const std::optional<std::u16string> appliedText = decodePayload(applied->stored, error);
        if (!stagedText.has_value() || !appliedText.has_value()) {
            return false;
        }
        std::vector<ValueSpan> stagedSpans;
        std::vector<ValueSpan> appliedSpans;
        if (!collectDocumentJournalColumnItems(*stagedText, &stagedSpans) ||
            !collectDocumentJournalColumnItems(*appliedText, &appliedSpans)) {
            setError(error, u"Коллекция граф журнала не опознана");
            return false;
        }
        std::vector<DocumentJournalColumnInfo> stagedColumns;
        std::vector<DocumentJournalColumnInfo> appliedColumns;
        for (const ValueSpan& span : stagedSpans) {
            DocumentJournalColumnInfo column;
            if (parseDocumentJournalColumnItem(
                    std::u16string_view(*stagedText).substr(span.start, span.end - span.start),
                    &column)) {
                stagedColumns.push_back(std::move(column));
            }
        }
        for (const ValueSpan& span : appliedSpans) {
            DocumentJournalColumnInfo column;
            if (parseDocumentJournalColumnItem(
                    std::u16string_view(*appliedText).substr(span.start, span.end - span.start),
                    &column)) {
                appliedColumns.push_back(std::move(column));
            }
        }
        const std::u16string tableName =
            u"_DocumentJournal" + numberText(journal->number);
        const std::u16string schemaTableName =
            u"DocumentJournal" + numberText(journal->number);
        std::vector<std::u16string> fieldLines;
        std::vector<std::u16string> removedFields;
        for (const DocumentJournalColumnInfo& column : stagedColumns) {
            const auto old = std::find_if(appliedColumns.begin(), appliedColumns.end(),
                                          [&](const DocumentJournalColumnInfo& candidate) {
                                              return candidate.uuid == column.uuid;
                                          });
            if (old == appliedColumns.end()) {
                if (column.indexed) {
                    setError(error, u"Графа «" + column.name +
                                        u"» индексируемая: индексы журнала пока не пишутся");
                    return false;
                }
                AttributeResult type;
                if (!documentJournalColumnType(stagedRows, referenceTables, column.references,
                                               &type, error)) {
                    return false;
                }
                const AttributeResult effective = withReference(type);
                const std::uint32_t fieldNumber = ++*maxField;
                for (const std::u16string& line : attributeFieldLines(fieldNumber, effective)) {
                    fieldLines.push_back(line);
                }
                const std::optional<std::u16string> withSchema = addSchemaFieldByName(
                    schemaText, schemaTableName,
                    attributeTableDraft(u"Fld" + numberText(fieldNumber), effective), error);
                if (!withSchema.has_value()) {
                    return false;
                }
                schemaText = *withSchema;
                const std::optional<std::u16string> withNames =
                    addDbNamesField(dbNamesText, column.uuid, fieldNumber, error);
                if (!withNames.has_value()) {
                    return false;
                }
                dbNamesText = *withNames;
                names = parseDbNameEntries(dbNamesText);
                continue;
            }
            if (old->indexed != column.indexed) {
                setError(error, u"Смена индексирования графы «" + column.name +
                                    u"» пока не поддержана: правьте платформой 1С");
                return false;
            }
            AttributeResult previousType;
            AttributeResult nextType;
            if (!documentJournalColumnType(stagedRows, referenceTables, old->references,
                                           &previousType, error) ||
                !documentJournalColumnType(stagedRows, referenceTables, column.references,
                                           &nextType, error)) {
                return false;
            }
            if (previousType.kind != nextType.kind || previousType.length != nextType.length ||
                previousType.digits != nextType.digits ||
                previousType.fraction != nextType.fraction ||
                previousType.referenceTable != nextType.referenceTable) {
                setError(error, u"Смена типа графы «" + column.name +
                                    u"» пока не поддержана: правьте платформой 1С");
                return false;
            }
        }
        for (const DocumentJournalColumnInfo& previous : appliedColumns) {
            const auto next = std::find_if(stagedColumns.begin(), stagedColumns.end(),
                                           [&](const DocumentJournalColumnInfo& candidate) {
                                               return candidate.uuid == previous.uuid;
                                           });
            if (next != stagedColumns.end()) {
                continue;
            }
            if (previous.indexed) {
                setError(error, u"Графа «" + previous.name +
                                    u"» индексируемая: индексы журнала пока не пишутся");
                return false;
            }
            const DbNameEntry* field = nullptr;
            for (const DbNameEntry& entry : names) {
                if (entry.kind == u"Fld" && entry.guid == previous.uuid) {
                    field = &entry;
                    break;
                }
            }
            if (field == nullptr) {
                setError(error, u"У графы «" + previous.name +
                                    u"» нет записи поля в DBNames: удалите её платформой 1С");
                return false;
            }
            AttributeResult type;
            if (!documentJournalColumnType(stagedRows, referenceTables, previous.references,
                                           &type, error)) {
                return false;
            }
            removedFields.push_back(attributeFieldName(field->number, withReference(type).kind));
            const std::optional<std::u16string> withoutSchema = removeSchemaFieldByName(
                schemaText, schemaTableName, u"Fld" + numberText(field->number), error);
            if (!withoutSchema.has_value()) {
                return false;
            }
            schemaText = *withoutSchema;
        }
        if (!removedFields.empty()) {
            if (!editor.removeTableFields(tableName, removedFields, error)) {
                return false;
            }
            *removed += removedFields.size();
        }
        if (!fieldLines.empty()) {
            if (!editor.addTableFields(tableName, fieldLines, error)) {
                return false;
            }
            *added += fieldLines.size();
        }
    }
    return true;
}

} // namespace
