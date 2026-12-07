namespace {

/// Коллекция реквизитов документа `45e46cbc-…` объявлена рядом с
/// `collectDocumentAttributeItems` выше: элемент — `{6,…}` с индексом в
/// отдельном месте (замер 8.3.27, ADR-0115).

/// Порождаемый тип вместо справочника: заголовок описателя `{40,…}`.
bool isDocumentText(std::u16string_view text) {
    cf::TextNode root;
    if (!cf::parseText(text, root, nullptr) || root.children.size() < 2) {
        return false;
    }
    const cf::TextNode& header = root.children[1];
    if (!header.isList() || header.children.empty()) {
        return false;
    }
    return header.children[0].scalar() == u"40";
}

bool findDocumentFile(const std::vector<FileRow>& rows, std::u16string_view document,
                      const FileRow** objectRow, std::u16string* objectText, DescriptorSpans* spans,
                      std::u16string* error) {
    for (const FileRow& row : rows) {
        if (row.name == kVersionsFile || row.name == kRootFile) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row.stored, nullptr);
        if (!text.has_value() || !isDocumentText(*text)) {
            continue;
        }
        DescriptorSpans candidate;
        if (!locateDescriptor(*text, row.name, candidate, nullptr)) {
            continue;
        }
        if (!v8::base::equalsIgnoreCase(candidate.name, document) &&
            !v8::base::equalsIgnoreCase(row.name, document)) {
            continue;
        }
        *objectRow = &row;
        *objectText = *text;
        *spans = std::move(candidate);
        return true;
    }
    setError(error, u"Документ «" + std::u16string(document) + u"» не найден в конфигурации");
    return false;
}

/// Индекс реквизита: у документа он лежит первым числом после узла `{27,…}`.
bool documentAttributeIndexed(std::u16string_view item) {
    cf::TextNode root;
    if (!cf::parseText(item, root, nullptr) || !root.isList() || root.children.empty()) {
        return false;
    }
    if (!root.children[0].isList()) {
        return false;
    }
    // Узел `{6,{27,…},<индекс>,1,1,0,{1,…}}`: индекс — третий элемент.
    const cf::TextNode& node = root.children[0];
    if (node.children.size() <= 2 || node.children[2].isList()) {
        return false;
    }
    return node.children[2].scalar() == u"1";
}

/// Элемент коллекции реквизитов документа: раскладка плана обмена (`{4,…}`)
/// с первым числом `6` и флагом индекса (замер 8.3.27, ADR-0115).
std::u16string buildDocumentAttributeItem(const AttributeResult& attribute, bool indexed) {
    const std::u16string pattern =
        attributePattern(attribute.kind, attribute.length, attribute.digits, attribute.fraction,
                         attributeTypeUuids(attribute));
    std::u16string item = u"{\r\n{6,\r\n{27,\r\n{2,\r\n{3,\r\n{1,0,";
    item += attribute.uuid;
    item += u"},";
    item += quoteString(attribute.name);
    item += u",\r\n";
    item += localizedList(attribute.synonym);
    item += u",";
    item += quoteString(attribute.comment);
    item += u",0,0,00000000-0000-0000-0000-000000000000,0},\r\n{\"Pattern\",\r\n";
    item += pattern;
    item += u"\r\n}\r\n},0,\r\n{0},\r\n{0},0,\"\",0,\r\n{\"U\"},\r\n{\"U\"},0,";
    item += u"00000000-0000-0000-0000-000000000000,2,0,\r\n{5006,0},\r\n{3,0,0},\r\n";
    item += u"{0,0},0,\r\n{0},\r\n{\"S\",\"\"},0,0,0},";
    item += indexed ? u"1,1,1,0,\r\n" : u"0,1,1,0,\r\n";
    item += u"{1,00000000-0000-0000-0000-000000000000}\r\n},0}";
    return item;
}

/// Вид объекта по uuid типа ссылки: справочник (`{57,…}`) или документ
/// (`{40,…}`); нужен и для текста типа, и для имени таблицы-цели.
bool objectByReferenceType(const std::vector<FileRow>& rows, std::u16string_view typeUuid,
                           std::u16string* name, std::u16string* objectUuid, bool* isDocument) {
    for (const FileRow& row : rows) {
        if (row.name == kVersionsFile || row.name == kRootFile) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row.stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        std::u16string candidateType;
        if (!referenceTypeUuidOf(*text, &candidateType) || candidateType != typeUuid) {
            continue;
        }
        cf::TextNode root;
        if (!cf::parseText(*text, root, nullptr) || root.children.size() < 2) {
            continue;
        }
        const cf::TextNode& header = root.children[1];
        if (!header.isList() || header.children.empty()) {
            continue;
        }
        const std::u16string kind = header.children[0].scalar();
        if (kind != u"40" && kind != u"57") {
            continue;
        }
        DescriptorSpans spans;
        if (!locateDescriptor(*text, row.name, spans, nullptr)) {
            continue;
        }
        *name = spans.name;
        *objectUuid = row.name;
        *isDocument = kind == u"40";
        return true;
    }
    return false;
}

void fillDocumentReferenceNames(const std::vector<FileRow>& rows, AttributeResult* attribute) {
    std::u16string typeText;
    for (const std::u16string& typeUuid : attribute->referenceTypeUuids) {
        std::u16string name;
        std::u16string uuid;
        bool isDocument = false;
        if (!objectByReferenceType(rows, typeUuid, &name, &uuid, &isDocument)) {
            continue;
        }
        attribute->referenceNames.push_back(name);
        if (attribute->referenceUuid.empty()) {
            attribute->referenceUuid = uuid;
            attribute->referenceTypeUuid = typeUuid;
        }
        if (!typeText.empty()) {
            typeText += u", ";
        }
        typeText += (isDocument ? u"ДокументСсылка." : u"СправочникСсылка.") + name;
    }
    if (!typeText.empty()) {
        attribute->typeText = typeText;
    }
}

/// Разрешает цели ссылки документа: `Catalog.<имя>` (как у справочника) и
/// `Document.<имя>`; у составной ссылки заполняются все типы.
bool resolveDocumentReferenceTargets(const std::vector<FileRow>& rows,
                                     const std::vector<std::u16string>& targets,
                                     AttributeResult* attribute, std::u16string* error) {
    if (targets.empty()) {
        setError(error, u"Для ссылочного реквизита укажите справочник или документ");
        return false;
    }
    attribute->referenceTypeUuids.clear();
    attribute->referenceNames.clear();
    std::u16string typeText;
    for (const std::u16string& target : targets) {
        const std::u16string trimmed = v8::base::trim(target);
        const bool asDocument = trimmed.rfind(u"Document.", 0) == 0;
        const bool asCatalog = trimmed.rfind(u"Catalog.", 0) == 0;
        std::u16string objectUuid;
        std::u16string typeUuid;
        std::u16string canonical;
        bool isDocument = false;
        if (asDocument) {
            const FileRow* row = nullptr;
            std::u16string text;
            DescriptorSpans spans;
            if (!findDocumentFile(rows, trimmed.substr(9), &row, &text, &spans, error)) {
                return false;
            }
            if (!referenceTypeUuidOf(text, &typeUuid)) {
                setError(error,
                         u"Не удалось определить тип ссылки документа «" + spans.name + u"»");
                return false;
            }
            objectUuid = row->name;
            canonical = spans.name;
            isDocument = true;
        } else {
            const std::u16string bare = asCatalog ? trimmed.substr(8) : trimmed;
            if (!resolveCatalogReference(rows, bare, &objectUuid, &typeUuid, &canonical, error)) {
                return false;
            }
        }
        if (attribute->referenceTypeUuids.empty()) {
            attribute->referenceUuid = objectUuid;
            attribute->referenceTypeUuid = typeUuid;
        } else {
            typeText += u", ";
        }
        attribute->referenceTypeUuids.push_back(typeUuid);
        attribute->referenceNames.push_back(canonical);
        typeText += (isDocument ? u"ДокументСсылка." : u"СправочникСсылка.") + canonical;
    }
    attribute->typeText = typeText;
    return true;
}

std::vector<std::u16string> documentReferenceTargets(const DocumentAttributeDraft& draft) {
    if (!draft.referenceNames.empty()) {
        return std::vector<std::u16string>(draft.referenceNames.begin(),
                                           draft.referenceNames.end());
    }
    std::vector<std::u16string> targets;
    std::size_t start = 0;
    while (start <= draft.referenceName.size()) {
        const std::size_t comma = draft.referenceName.find(u',', start);
        const std::u16string part =
            v8::base::trim(std::u16string_view(draft.referenceName)
                               .substr(start, comma == std::u16string::npos ? std::u16string::npos
                                                                            : comma - start));
        if (!part.empty()) {
            targets.push_back(part);
        }
        if (comma == std::u16string::npos) {
            break;
        }
        start = comma + 1;
    }
    return targets;
}

/// Переписывает элемент коллекции реквизитов документа: `staged` — новый
/// текст, `updated` — старый текст с заменой одного элемента.
bool rewriteDocumentAttributeCollection(std::u16string* text, std::uint32_t count, ValueSpan list,
                                        ValueSpan countSpan, const std::u16string& replacement,
                                        bool remove, const ValueSpan& removed) {
    if (remove) {
        std::u16string fresh = u"{" + std::u16string(kDocumentAttributesCollection) + u"," +
                               numberText(count > 0 ? count - 1 : 0);
        std::vector<ValueSpan> items;
        if (!collectDocumentAttributeItems(*text, &items)) {
            return false;
        }
        for (const ValueSpan& item : items) {
            if (item.start == removed.start) {
                continue;
            }
            fresh += u",\r\n" + std::u16string(text->substr(item.start, item.end - item.start));
        }
        fresh += u"}";
        text->replace(list.start, list.end - list.start, fresh);
        return true;
    }
    const std::u16string newCount = numberText(count + 1);
    const std::ptrdiff_t delta = static_cast<std::ptrdiff_t>(newCount.size()) -
                                 static_cast<std::ptrdiff_t>(countSpan.end - countSpan.start);
    text->replace(countSpan.start, countSpan.end - countSpan.start, newCount);
    const std::size_t close =
        static_cast<std::size_t>(static_cast<std::ptrdiff_t>(list.end - 1) + delta);
    text->insert(close, u",\r\n" + replacement);
    return true;
}

bool writeDocumentText(DatabaseEditor& editor, const FileRow& row, const std::vector<FileRow>& rows,
                       const std::u16string& updated, std::u16string* error) {
    const std::vector<std::uint8_t> payload = encodePayload(updated);
    if (!replaceFileRow(editor, kStagedTable, row, v8::storage::deflateStored(payload),
                        payload.size(), error)) {
        return false;
    }
    return bumpStagedVersions(editor, rows, row.name, error);
}

} // namespace

bool listDocumentAttributes(const std::filesystem::path& databasePath, std::u16string_view document,
                            std::vector<AttributeResult>* attributes, std::u16string* error) {
    attributes->clear();
    const std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    std::vector<FileRow> rows;
    if (currentFileTable(*database, &rows, error) == nullptr) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findDocumentFile(rows, document, &objectRow, &objectText, &spans, error)) {
        return false;
    }
    std::vector<ValueSpan> items;
    if (!collectDocumentAttributeItems(objectText, &items)) {
        setError(error, u"Коллекция реквизитов документа «" + spans.name + u"» не опознана");
        return false;
    }
    for (const ValueSpan& item : items) {
        AttributeResult attribute;
        const std::u16string_view itemText =
            std::u16string_view(objectText).substr(item.start, item.end - item.start);
        if (!parseAttributeItem(itemText, &attribute)) {
            continue;
        }
        fillDocumentReferenceNames(rows, &attribute);
        attributes->push_back(std::move(attribute));
    }
    return true;
}

bool addDocumentAttribute(DatabaseEditor& editor, const DocumentAttributeDraft& draft,
                          AttributeResult* result, std::u16string* error) {
    const std::u16string document = v8::base::trim(draft.document);
    const std::u16string name = v8::base::trim(draft.name);
    if (document.empty()) {
        setError(error, u"Не указано имя документа");
        return false;
    }
    if (!isValidObjectName(name)) {
        setError(error, u"Недопустимое имя реквизита: «" + name + u"»");
        return false;
    }
    if (isReservedDocumentAttributeName(name)) {
        setError(error, u"Имя «" + name + u"» зарезервировано платформой");
        return false;
    }
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findDocumentFile(rows, document, &objectRow, &objectText, &spans, error)) {
        return false;
    }
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findAttributeCollectionWith(objectText, kDocumentAttributesCollection, &list, &count,
                                     &countSpan)) {
        setError(error, u"В тексте документа «" + spans.name + u"» нет коллекции реквизитов");
        return false;
    }
    std::vector<ValueSpan> items;
    if (!collectDocumentAttributeItems(objectText, &items)) {
        setError(error, u"Коллекция реквизитов документа «" + spans.name + u"» не опознана");
        return false;
    }
    for (const ValueSpan& item : items) {
        AttributeResult existing;
        if (parseAttributeItem(
                std::u16string_view(objectText).substr(item.start, item.end - item.start),
                &existing) &&
            v8::base::equalsIgnoreCase(existing.name, name)) {
            setError(error, u"Реквизит «" + name + u"» уже есть у документа «" + spans.name + u"»");
            return false;
        }
    }

    AttributeResult attribute;
    attribute.uuid = v8::base::Guid::generate().toString();
    attribute.name = name;
    attribute.synonym = v8::base::trim(draft.synonym);
    attribute.comment = draft.comment;
    attribute.kind = draft.kind;
    attribute.length = draft.length;
    attribute.digits = draft.digits;
    attribute.fraction = draft.fraction;
    attribute.typeText =
        attributeTypeText(attribute.kind, attribute.length, attribute.digits, attribute.fraction);
    if (attribute.kind == AttributeKind::Reference) {
        if (!resolveDocumentReferenceTargets(rows, documentReferenceTargets(draft), &attribute,
                                             error)) {
            return false;
        }
    }
    const std::u16string item = buildDocumentAttributeItem(attribute, false);
    std::u16string updated = objectText;
    if (!rewriteDocumentAttributeCollection(&updated, count, list, countSpan, item, false,
                                            ValueSpan{})) {
        setError(error, u"Коллекция реквизитов документа «" + spans.name + u"» не опознана");
        return false;
    }
    if (!writeDocumentText(editor, *objectRow, rows, updated, error)) {
        return false;
    }
    if (result != nullptr) {
        *result = std::move(attribute);
    }
    // Документ не должен зависеть от платформы: применяем CONFIGSAVE сами,
    // включая поле таблицы _Document<NN> (ADR-0115).
    return applyStagedConfiguration(editor, nullptr, error);
}

bool updateDocumentAttribute(DatabaseEditor& editor, const DocumentAttributeUpdate& update,
                             AttributeResult* result, std::u16string* error) {
    const std::u16string document = v8::base::trim(update.document);
    const std::u16string name = v8::base::trim(update.name);
    if (document.empty() || name.empty()) {
        setError(error, u"Не указаны документ и имя реквизита");
        return false;
    }
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findDocumentFile(rows, document, &objectRow, &objectText, &spans, error)) {
        return false;
    }
    std::vector<ValueSpan> items;
    if (!collectDocumentAttributeItems(objectText, &items)) {
        setError(error, u"Коллекция реквизитов документа «" + spans.name + u"» не опознана");
        return false;
    }
    AttributeResult current;
    ValueSpan itemSpan;
    bool indexed = false;
    bool found = false;
    for (const ValueSpan& item : items) {
        const std::u16string_view itemText =
            std::u16string_view(objectText).substr(item.start, item.end - item.start);
        AttributeResult candidate;
        if (parseAttributeItem(itemText, &candidate) &&
            v8::base::equalsIgnoreCase(candidate.name, name)) {
            current = candidate;
            itemSpan = item;
            indexed = documentAttributeIndexed(itemText);
            found = true;
            break;
        }
    }
    if (!found) {
        setError(error, u"У документа «" + spans.name + u"» нет реквизита «" + name + u"»");
        return false;
    }
    AttributeResult next = current;
    if (update.newName.has_value()) {
        next.name = v8::base::trim(*update.newName);
        if (!isValidObjectName(next.name)) {
            setError(error, u"Недопустимое имя реквизита: «" + next.name + u"»");
            return false;
        }
        if (isReservedDocumentAttributeName(next.name)) {
            setError(error, u"Имя «" + next.name + u"» зарезервировано платформой");
            return false;
        }
        for (const ValueSpan& other : items) {
            if (other.start == itemSpan.start) {
                continue;
            }
            AttributeResult candidate;
            if (parseAttributeItem(
                    std::u16string_view(objectText).substr(other.start, other.end - other.start),
                    &candidate) &&
                v8::base::equalsIgnoreCase(candidate.name, next.name)) {
                setError(error, u"Реквизит «" + next.name + u"» уже есть у документа «" +
                                    spans.name + u"»");
                return false;
            }
        }
    }
    if (update.synonym.has_value()) {
        next.synonym = *update.synonym;
    }
    if (update.comment.has_value()) {
        next.comment = *update.comment;
    }
    if (update.kind.has_value()) {
        next.kind = *update.kind;
    }
    if (update.length.has_value()) {
        next.length = *update.length;
    }
    if (update.digits.has_value()) {
        next.digits = *update.digits;
    }
    if (update.fraction.has_value()) {
        next.fraction = *update.fraction;
    }
    if (update.referenceName.has_value()) {
        DocumentAttributeDraft referenceDraft;
        referenceDraft.referenceName = *update.referenceName;
        if (!resolveDocumentReferenceTargets(rows, documentReferenceTargets(referenceDraft), &next,
                                             error)) {
            return false;
        }
    }
    next.typeText = attributeTypeText(next.kind, next.length, next.digits, next.fraction);
    if (next.kind == AttributeKind::Reference && update.referenceName.has_value()) {
        fillDocumentReferenceNames(rows, &next);
    }
    const std::u16string item = buildDocumentAttributeItem(next, indexed);
    std::u16string updated = objectText;
    updated.replace(itemSpan.start, itemSpan.end - itemSpan.start, item);
    if (!writeDocumentText(editor, *objectRow, rows, updated, error)) {
        return false;
    }
    if (result != nullptr) {
        *result = std::move(next);
    }
    return applyStagedConfiguration(editor, nullptr, error);
}

bool removeDocumentAttribute(DatabaseEditor& editor, std::u16string_view document,
                             std::u16string_view attributeName, std::u16string* error) {
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findDocumentFile(rows, document, &objectRow, &objectText, &spans, error)) {
        return false;
    }
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findAttributeCollectionWith(objectText, kDocumentAttributesCollection, &list, &count,
                                     &countSpan)) {
        setError(error, u"В тексте документа «" + spans.name + u"» нет коллекции реквизитов");
        return false;
    }
    std::vector<ValueSpan> items;
    if (!collectDocumentAttributeItems(objectText, &items)) {
        setError(error, u"Коллекция реквизитов документа «" + spans.name + u"» не опознана");
        return false;
    }
    std::optional<ValueSpan> target;
    for (const ValueSpan& item : items) {
        AttributeResult candidate;
        if (parseAttributeItem(
                std::u16string_view(objectText).substr(item.start, item.end - item.start),
                &candidate) &&
            v8::base::equalsIgnoreCase(candidate.name, attributeName)) {
            target = item;
            break;
        }
    }
    if (!target.has_value()) {
        setError(error, u"У документа «" + spans.name + u"» нет реквизита «" +
                            std::u16string(attributeName) + u"»");
        return false;
    }
    std::u16string updated = objectText;
    if (!rewriteDocumentAttributeCollection(&updated, count, list, countSpan, {}, true, *target)) {
        setError(error, u"Коллекция реквизитов документа «" + spans.name + u"» не опознана");
        return false;
    }
    if (!writeDocumentText(editor, *objectRow, rows, updated, error)) {
        return false;
    }
    return applyStagedConfiguration(editor, nullptr, error);
}
