namespace {

/// Стандартные имена строки табличной части документа: только «Ссылка» и
/// «НомерСтроки» — «Наименование», «Код» и прочие реквизиты справочника здесь
/// обычные имена (в платформенной ТЧ «РасходТовара» есть реквизит
/// «Наименование»).  Общий `isReservedTabularAttributeName` для документа не
/// годится: он отвергает шире.
bool isReservedDocumentTabularAttributeName(std::u16string_view name) {
    return reservedNameIn(name, {u"Ссылка", u"НомерСтроки"});
}

/// Табличные части документа (ADR-0116): коллекция `21c53e09-…` вместо
/// справочной `932159f9-…`, элемент — `{2,{11,…},5}` вместо `{1,{11,…},0}`.
/// Реквизиты строки, физическая таблица `_Document<NN>_VT<M>`, запись
/// `DBSCHEMA` и строки `DBNames` строятся общим движком табличных частей.

/// Дописывает элемент в коллекцию описателя: пустая коллекция заменяется
/// целиком, иначе счётчик растёт на единицу и элемент вставляется перед
/// закрывающей скобкой.
bool appendToCollection(std::u16string* text, std::u16string_view collection,
                        const ValueSpan& list, std::uint32_t count,
                        const ValueSpan& countSpan, const std::u16string& item) {
    if (count == 0) {
        const std::u16string replacement =
            u"{" + std::u16string(collection) + u",1,\r\n" + item + u"}";
        text->replace(list.start, list.end - list.start, replacement);
        return true;
    }
    const std::u16string newCount = numberText(count + 1);
    const std::ptrdiff_t delta = static_cast<std::ptrdiff_t>(newCount.size()) -
                                 static_cast<std::ptrdiff_t>(countSpan.end - countSpan.start);
    text->replace(countSpan.start, countSpan.end - countSpan.start, newCount);
    const std::size_t close =
        static_cast<std::size_t>(static_cast<std::ptrdiff_t>(list.end - 1) + delta);
    text->insert(close, u",\r\n" + item);
    return true;
}

/// Индекс элемента ТЧ документа по имени: span в тексте документа и uuid.
bool findDocumentTabularItem(const std::u16string& objectText, std::u16string_view sectionName,
                             ValueSpan* itemSpan, std::u16string* uuid, std::u16string* error) {
    std::vector<ValueSpan> items;
    if (!collectCollectionItems(objectText, kDocumentTabularSectionsCollection, &items)) {
        setError(error, u"Коллекция табличных частей документа не опознана");
        return false;
    }
    for (const ValueSpan& item : items) {
        cf::TextNode root;
        if (!cf::parseText(
                std::u16string_view(objectText).substr(item.start, item.end - item.start), root,
                nullptr)) {
            continue;
        }
        const cf::TextNode* descriptor = findNamedDescriptor(root, 0);
        if (descriptor == nullptr) {
            continue;
        }
        std::u16string candidateUuid;
        std::u16string candidateName;
        std::u16string candidateSynonym;
        std::u16string candidateComment;
        readNameSynonymComment(*descriptor, &candidateUuid, &candidateName, &candidateSynonym,
                               &candidateComment);
        if (v8::base::equalsIgnoreCase(candidateName, sectionName)) {
            *itemSpan = item;
            *uuid = candidateUuid;
            return true;
        }
    }
    setError(error, u"ТЧ документа «" + std::u16string(sectionName) + u"» не найдена");
    return false;
}

/// Номер строки табличной части из `DBNames`: `{uuid ТЧ,"LineNo",N}`.
std::uint32_t documentTabularLineNumber(std::u16string_view dbNamesText,
                                        std::u16string_view sectionUuid) {
    for (const DbNameEntry& entry : parseDbNameEntries(std::u16string(dbNamesText))) {
        if (entry.kind == u"LineNo" && entry.guid == std::u16string(sectionUuid)) {
            return entry.number;
        }
    }
    return 0;
}

/// Реквизиты строки ТЧ из текста её элемента: коллекция `888744e1-…`.
std::vector<AttributeResult> documentTabularAttributes(std::u16string_view itemText) {
    std::vector<AttributeResult> attributes;
    std::vector<ValueSpan> attributeItems;
    if (!collectCollectionItems(itemText, kTabularAttributesCollection, &attributeItems)) {
        return attributes;
    }
    for (const ValueSpan& attributeItem : attributeItems) {
        AttributeResult attribute;
        if (parseTabularAttribute(
                itemText.substr(attributeItem.start, attributeItem.end - attributeItem.start),
                &attribute)) {
            attributes.push_back(std::move(attribute));
        }
    }
    return attributes;
}

/// Переводит разобранные ТЧ в результат чтения: номер строки из `DBNames` и
/// имена целей ссылок по заголовкам справочников и документов.
std::vector<DocumentTabularSectionInfo> documentTabularInfos(
    const std::vector<TabularSectionResult>& parsed, std::u16string_view dbNamesText,
    const std::vector<FileRow>& rows) {
    std::vector<DocumentTabularSectionInfo> sections;
    for (const TabularSectionResult& section : parsed) {
        DocumentTabularSectionInfo info;
        info.uuid = section.uuid;
        info.name = section.name;
        info.synonym = section.synonym;
        info.comment = section.comment;
        info.tableNumber = section.tableNumber;
        info.lineNumber = documentTabularLineNumber(dbNamesText, section.uuid);
        info.tableName = section.tableName;
        for (AttributeResult attribute : section.attributes) {
            if (attribute.kind == AttributeKind::Reference && !rows.empty()) {
                fillDocumentReferenceNames(rows, &attribute);
            }
            info.attributes.push_back(std::move(attribute));
        }
        sections.push_back(std::move(info));
    }
    return sections;
}

/// Проверяет новые реквизиты ТЧ: имя, зарезервированные имена, повторы и
/// цели ссылок; возвращает готовые элементы описателя.
bool buildDocumentTabularAttributes(const std::vector<FileRow>& rows,
                                    const std::vector<DocumentAttributeDraft>& drafts,
                                    const std::u16string& sectionName,
                                    std::vector<std::u16string>* items,
                                    std::vector<AttributeResult>* results,
                                    std::u16string* error) {
    for (const DocumentAttributeDraft& draft : drafts) {
        const std::u16string name = v8::base::trim(draft.name);
        if (!isValidObjectName(name)) {
            setError(error, u"Недопустимое имя реквизита ТЧ: «" + name + u"»");
            return false;
        }
        if (isReservedDocumentTabularAttributeName(name)) {
            setError(error, u"Имя «" + name + u"» зарезервировано платформой");
            return false;
        }
        for (const AttributeResult& existing : *results) {
            if (v8::base::equalsIgnoreCase(existing.name, name)) {
                setError(error, u"Реквизит «" + name + u"» уже есть в ТЧ «" + sectionName +
                                    u"»");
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
            attributeTypeText(attribute.kind, attribute.length, attribute.digits,
                              attribute.fraction);
        if (attribute.kind == AttributeKind::Reference) {
            if (!resolveDocumentReferenceTargets(rows, documentReferenceTargets(draft),
                                                 &attribute, error)) {
                return false;
            }
        }
        items->push_back(buildTabularAttributeItem(attribute));
        results->push_back(std::move(attribute));
    }
    return true;
}

/// Читает текст документа из неприменённой конфигурации (как конфигуратор).
bool readDocumentText(const std::filesystem::path& databasePath, std::u16string_view document,
                      std::vector<FileRow>* rows, std::u16string* objectText,
                      std::u16string* objectUuid, std::u16string* dbNamesText,
                      std::u16string* error) {
    const std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    if (currentFileTable(*database, rows, error) == nullptr) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    DescriptorSpans spans;
    if (!findDocumentFile(*rows, v8::base::trim(document), &objectRow, objectText, &spans,
                          error)) {
        return false;
    }
    *objectUuid = objectRow->name;
    return readDbNamesFromDatabase(*database, *dbNamesText, error);
}

}  // namespace

bool parseDocumentTabularSectionsText(
    std::u16string_view documentText, std::u16string_view documentUuid,
    std::u16string_view dbNamesText, std::vector<DocumentTabularSectionInfo>* sections,
    std::u16string* error) {
    std::vector<TabularSectionResult> parsed;
    if (!parseTabularSectionsWith(documentText, documentUuid, dbNamesText, kDocumentTabularOwner,
                                  &parsed, error)) {
        return false;
    }
    *sections = documentTabularInfos(parsed, dbNamesText, {});
    return true;
}

bool listDocumentTabularSections(const std::filesystem::path& databasePath,
                                 std::u16string_view document,
                                 std::vector<DocumentTabularSectionInfo>* sections,
                                 std::u16string* error) {
    sections->clear();
    std::vector<FileRow> rows;
    std::u16string objectText;
    std::u16string objectUuid;
    std::u16string dbNamesText;
    if (!readDocumentText(databasePath, document, &rows, &objectText, &objectUuid, &dbNamesText,
                          error)) {
        return false;
    }
    std::vector<TabularSectionResult> parsed;
    if (!parseTabularSectionsWith(objectText, objectUuid, dbNamesText, kDocumentTabularOwner,
                                  &parsed, error)) {
        return false;
    }
    *sections = documentTabularInfos(parsed, dbNamesText, rows);
    return true;
}

bool addDocumentTabularSection(DatabaseEditor& editor, const DocumentTabularSectionDraft& draft,
                               DocumentTabularSectionInfo* result, std::u16string* error) {
    const std::u16string document = v8::base::trim(draft.document);
    const std::u16string name = v8::base::trim(draft.name);
    if (document.empty() || name.empty()) {
        setError(error, u"Не указаны документ и имя табличной части");
        return false;
    }
    if (!isValidObjectName(name)) {
        setError(error, u"Недопустимое имя табличной части: «" + name + u"»");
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
    if (!findCollectionByGuid(objectText, kDocumentTabularSectionsCollection, &list, &count,
                              &countSpan)) {
        setError(error, u"В тексте документа «" + spans.name +
                            u"» нет коллекции табличных частей");
        return false;
    }
    std::vector<ValueSpan> sectionItems;
    if (collectCollectionItems(objectText, kDocumentTabularSectionsCollection, &sectionItems)) {
        for (const ValueSpan& item : sectionItems) {
            cf::TextNode root;
            if (!cf::parseText(std::u16string_view(objectText).substr(item.start,
                                                                     item.end - item.start),
                               root, nullptr)) {
                continue;
            }
            const cf::TextNode* descriptor = findNamedDescriptor(root, 0);
            if (descriptor == nullptr) {
                continue;
            }
            std::u16string existingUuid;
            std::u16string existingName;
            std::u16string existingSynonym;
            std::u16string existingComment;
            readNameSynonymComment(*descriptor, &existingUuid, &existingName, &existingSynonym,
                                   &existingComment);
            if (v8::base::equalsIgnoreCase(existingName, name)) {
                setError(error, u"Табличная часть «" + name + u"» уже есть у документа «" +
                                    spans.name + u"»");
                return false;
            }
        }
    }
    std::vector<std::u16string> attributeItems;
    std::vector<AttributeResult> attributes;
    if (!buildDocumentTabularAttributes(rows, draft.attributes, name, &attributeItems,
                                        &attributes, error)) {
        return false;
    }
    const std::u16string uuid = v8::base::Guid::generate().toString();
    const std::u16string item =
        buildTabularSectionItem(kDocumentTabularOwner, uuid, name,
                                v8::base::trim(draft.synonym), draft.comment, attributeItems);
    std::u16string updated = objectText;
    if (!appendToCollection(&updated, kDocumentTabularSectionsCollection, list, count, countSpan,
                            item)) {
        setError(error, u"Коллекция табличных частей документа «" + spans.name +
                            u"» не опознана");
        return false;
    }
    if (!writeDocumentText(editor, *objectRow, rows, updated, error)) {
        return false;
    }
    // ТЧ меняет структуру базы: таблицу `_Document<NN>_VT<M>`, `DBSCHEMA` и
    // `DBNames` заводит своё применение (ADR-0116).
    if (!applyStagedConfiguration(editor, nullptr, error)) {
        return false;
    }
    if (result != nullptr) {
        DocumentTabularSectionInfo info;
        info.uuid = uuid;
        info.name = name;
        info.synonym = v8::base::trim(draft.synonym);
        info.comment = draft.comment;
        std::u16string dbNamesText;
        std::uint32_t dbNamesRecord = 0;
        if (readDbNames(editor, dbNamesText, dbNamesRecord, error)) {
            const std::vector<DbNameEntry> entries = parseDbNameEntries(dbNamesText);
            std::uint32_t documentNumber = 0;
            for (const DbNameEntry& entry : entries) {
                if (entry.kind == u"Document" && entry.guid == objectRow->name) {
                    documentNumber = entry.number;
                }
                if (entry.kind == u"VT" && entry.guid == uuid) {
                    info.tableNumber = entry.number;
                }
                if (entry.kind == u"LineNo" && entry.guid == uuid) {
                    info.lineNumber = entry.number;
                }
            }
            if (documentNumber != 0 && info.tableNumber != 0) {
                info.tableName = u"_Document" + numberText(documentNumber) + u"_VT" +
                                 numberText(info.tableNumber);
            }
        }
        info.attributes = std::move(attributes);
        *result = std::move(info);
    }
    return true;
}

bool removeDocumentTabularSection(DatabaseEditor& editor, std::u16string_view document,
                                  std::u16string_view section, std::u16string* error) {
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findDocumentFile(rows, v8::base::trim(document), &objectRow, &objectText, &spans,
                          error)) {
        return false;
    }
    ValueSpan sectionSpan;
    std::u16string sectionUuid;
    if (!findDocumentTabularItem(objectText, v8::base::trim(section), &sectionSpan, &sectionUuid,
                                 error)) {
        return false;
    }
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findCollectionByGuid(objectText, kDocumentTabularSectionsCollection, &list, &count,
                              &countSpan)) {
        setError(error, u"Коллекция табличных частей документа не опознана");
        return false;
    }
    std::u16string updated =
        eraseCollectionItem(objectText, sectionSpan, countSpan, count, list.end);
    if (!writeDocumentText(editor, *objectRow, rows, updated, error)) {
        return false;
    }
    // Физическую таблицу платформа не удаляет (замер ADR-0044), поэтому и
    // своё применение её не трогает: уходит только элемент описателя.
    return applyStagedConfiguration(editor, nullptr, error);
}

bool addDocumentTabularAttribute(DatabaseEditor& editor, std::u16string_view document,
                                 std::u16string_view section,
                                 const DocumentAttributeDraft& draft, AttributeResult* result,
                                 std::u16string* error) {
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findDocumentFile(rows, v8::base::trim(document), &objectRow, &objectText, &spans,
                          error)) {
        return false;
    }
    ValueSpan sectionSpan;
    std::u16string sectionUuid;
    if (!findDocumentTabularItem(objectText, v8::base::trim(section), &sectionSpan, &sectionUuid,
                                 error)) {
        return false;
    }
    std::u16string itemText =
        objectText.substr(sectionSpan.start, sectionSpan.end - sectionSpan.start);
    std::vector<AttributeResult> existing = documentTabularAttributes(itemText);
    std::vector<std::u16string> attributeItems;
    std::vector<AttributeResult> built;
    if (!buildDocumentTabularAttributes(rows, {draft}, v8::base::trim(section), &attributeItems,
                                        &built, error)) {
        return false;
    }
    for (const AttributeResult& attribute : existing) {
        if (v8::base::equalsIgnoreCase(attribute.name, built.front().name)) {
            setError(error, u"Реквизит «" + built.front().name + u"» уже есть в ТЧ «" +
                                v8::base::trim(section) + u"»");
            return false;
        }
    }
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findCollectionByGuid(itemText, kTabularAttributesCollection, &list, &count,
                              &countSpan)) {
        setError(error, u"В ТЧ «" + v8::base::trim(section) + u"» нет коллекции реквизитов");
        return false;
    }
    if (!appendToCollection(&itemText, kTabularAttributesCollection, list, count, countSpan,
                            attributeItems.front())) {
        setError(error, u"Коллекция реквизитов ТЧ «" + v8::base::trim(section) +
                            u"» не опознана");
        return false;
    }
    std::u16string updated = objectText;
    updated.replace(sectionSpan.start, sectionSpan.end - sectionSpan.start, itemText);
    if (!writeDocumentText(editor, *objectRow, rows, updated, error)) {
        return false;
    }
    if (result != nullptr) {
        *result = built.front();
    }
    return applyStagedConfiguration(editor, nullptr, error);
}

bool updateDocumentTabularAttribute(DatabaseEditor& editor, std::u16string_view document,
                                    std::u16string_view section,
                                    const DocumentAttributeUpdate& update,
                                    AttributeResult* result, std::u16string* error) {
    const std::u16string name = v8::base::trim(update.name);
    if (name.empty()) {
        setError(error, u"Не указано имя реквизита ТЧ");
        return false;
    }
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findDocumentFile(rows, v8::base::trim(document), &objectRow, &objectText, &spans,
                          error)) {
        return false;
    }
    ValueSpan sectionSpan;
    std::u16string sectionUuid;
    if (!findDocumentTabularItem(objectText, v8::base::trim(section), &sectionSpan, &sectionUuid,
                                 error)) {
        return false;
    }
    std::u16string itemText =
        objectText.substr(sectionSpan.start, sectionSpan.end - sectionSpan.start);
    std::vector<AttributeResult> existing = documentTabularAttributes(itemText);
    AttributeResult current;
    bool found = false;
    for (const AttributeResult& candidate : existing) {
        if (v8::base::equalsIgnoreCase(candidate.name, name)) {
            current = candidate;
            found = true;
            break;
        }
    }
    if (!found) {
        setError(error, u"В ТЧ «" + v8::base::trim(section) + u"» нет реквизита «" + name + u"»");
        return false;
    }
    AttributeResult next = current;
    if (update.newName.has_value()) {
        next.name = v8::base::trim(*update.newName);
        if (!isValidObjectName(next.name)) {
            setError(error, u"Недопустимое имя реквизита ТЧ: «" + next.name + u"»");
            return false;
        }
        if (isReservedDocumentTabularAttributeName(next.name)) {
            setError(error, u"Имя «" + next.name + u"» зарезервировано платформой");
            return false;
        }
        for (const AttributeResult& candidate : existing) {
            if (v8::base::equalsIgnoreCase(candidate.name, name)) {
                continue;
            }
            if (v8::base::equalsIgnoreCase(candidate.name, next.name)) {
                setError(error, u"Реквизит «" + next.name + u"» уже есть в ТЧ «" +
                                    v8::base::trim(section) + u"»");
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
    std::vector<ValueSpan> attributeItems;
    if (!collectCollectionItems(itemText, kTabularAttributesCollection, &attributeItems)) {
        setError(error, u"В ТЧ «" + v8::base::trim(section) + u"» нет коллекции реквизитов");
        return false;
    }
    const std::u16string replacement = buildTabularAttributeItem(next);
    for (const ValueSpan& attributeItem : attributeItems) {
        AttributeResult candidate;
        if (!parseTabularAttribute(
                std::u16string_view(itemText).substr(attributeItem.start,
                                                     attributeItem.end - attributeItem.start),
                &candidate)) {
            continue;
        }
        if (!v8::base::equalsIgnoreCase(candidate.name, name)) {
            continue;
        }
        itemText.replace(attributeItem.start, attributeItem.end - attributeItem.start,
                         replacement);
        break;
    }
    std::u16string updated = objectText;
    updated.replace(sectionSpan.start, sectionSpan.end - sectionSpan.start, itemText);
    if (!writeDocumentText(editor, *objectRow, rows, updated, error)) {
        return false;
    }
    if (result != nullptr) {
        *result = std::move(next);
    }
    return applyStagedConfiguration(editor, nullptr, error);
}

bool removeDocumentTabularAttribute(DatabaseEditor& editor, std::u16string_view document,
                                    std::u16string_view section,
                                    std::u16string_view attributeName, std::u16string* error) {
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findDocumentFile(rows, v8::base::trim(document), &objectRow, &objectText, &spans,
                          error)) {
        return false;
    }
    ValueSpan sectionSpan;
    std::u16string sectionUuid;
    if (!findDocumentTabularItem(objectText, v8::base::trim(section), &sectionSpan, &sectionUuid,
                                 error)) {
        return false;
    }
    std::u16string itemText =
        objectText.substr(sectionSpan.start, sectionSpan.end - sectionSpan.start);
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findCollectionByGuid(itemText, kTabularAttributesCollection, &list, &count,
                              &countSpan)) {
        setError(error, u"В ТЧ «" + v8::base::trim(section) + u"» нет коллекции реквизитов");
        return false;
    }
    std::vector<ValueSpan> attributeItems;
    if (!collectCollectionItems(itemText, kTabularAttributesCollection, &attributeItems)) {
        setError(error, u"Коллекция реквизитов ТЧ «" + v8::base::trim(section) +
                            u"» не опознана");
        return false;
    }
    std::optional<ValueSpan> target;
    for (const ValueSpan& attributeItem : attributeItems) {
        AttributeResult candidate;
        if (parseTabularAttribute(
                std::u16string_view(itemText).substr(attributeItem.start,
                                                     attributeItem.end - attributeItem.start),
                &candidate) &&
            v8::base::equalsIgnoreCase(candidate.name, attributeName)) {
            target = attributeItem;
            break;
        }
    }
    if (!target.has_value()) {
        setError(error, u"В ТЧ «" + v8::base::trim(section) + u"» нет реквизита «" +
                            std::u16string(attributeName) + u"»");
        return false;
    }
    itemText = eraseCollectionItem(itemText, *target, countSpan, count, list.end);
    std::u16string updated = objectText;
    updated.replace(sectionSpan.start, sectionSpan.end - sectionSpan.start, itemText);
    if (!writeDocumentText(editor, *objectRow, rows, updated, error)) {
        return false;
    }
    return applyStagedConfiguration(editor, nullptr, error);
}
