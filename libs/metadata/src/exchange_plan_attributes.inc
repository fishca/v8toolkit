namespace {

constexpr char16_t kExchangePlanAttributesCollection[] =
    u"1a1b4fea-e093-470d-94ff-1d2f16cda2ab";

bool findExchangePlanFile(const std::vector<FileRow>& rows, std::u16string_view plan,
                          const FileRow** objectRow, std::u16string* objectText,
                          DescriptorSpans* spans, std::u16string* error) {
    const FileRow* rootRow = findFile(rows, kRootFile);
    if (rootRow == nullptr) {
        setError(error, u"В базе нет применённой конфигурации (в CONFIG нет файла root)");
        return false;
    }
    const std::optional<std::u16string> rootText = decodePayload(rootRow->stored, error);
    const std::optional<std::u16string> configUuid =
        rootText.has_value() ? rootObjectUuid(*rootText) : std::nullopt;
    if (!configUuid.has_value()) {
        setError(error, u"Файл root не содержит идентификатор конфигурации");
        return false;
    }
    const FileRow* configRow = findFile(rows, *configUuid);
    if (configRow == nullptr) {
        setError(error, u"В конфигурации нет файла " + *configUuid);
        return false;
    }
    const std::optional<std::u16string> configText = decodePayload(configRow->stored, error);
    if (!configText.has_value()) {
        return false;
    }
    std::u16string listError;
    const std::vector<std::u16string> uuids =
        classListUuids(*configText, kExchangePlansClass, &listError);
    if (!listError.empty()) {
        setError(error, listError);
        return false;
    }
    for (const std::u16string& uuid : uuids) {
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        DescriptorSpans candidate;
        if (!locateDescriptor(*text, uuid, candidate, nullptr)) {
            continue;
        }
        if (!v8::base::equalsIgnoreCase(candidate.name, plan) &&
            !v8::base::equalsIgnoreCase(uuid, plan)) {
            continue;
        }
        *objectRow = row;
        *objectText = *text;
        *spans = std::move(candidate);
        return true;
    }
    setError(error, u"План обмена «" + std::u16string(plan) + u"» не найден в конфигурации");
    return false;
}

/// Границы коллекции `{1a1b4fea-…,N,…}` в описателе плана обмена.
bool findExchangePlanAttributeCollection(std::u16string_view text, ValueSpan* list,
                                         std::uint32_t* count, ValueSpan* countSpan) {
    const std::u16string needle =
        u"{" + std::u16string(kExchangePlanAttributesCollection);
    const std::size_t open = text.find(needle);
    if (open == std::u16string_view::npos) {
        return false;
    }
    std::size_t i = open + 1;
    if (!skipValue(text, i) || !skipSpaces(text, i) || text[i] != u',') {
        return false;
    }
    ++i;
    const std::optional<ValueSpan> number = nextValueSpan(text, i);
    if (!number.has_value()) {
        return false;
    }
    std::uint32_t parsed = 0;
    for (std::size_t k = number->start; k < number->end; ++k) {
        if (text[k] < u'0' || text[k] > u'9') {
            return false;
        }
        parsed = parsed * 10 + static_cast<std::uint32_t>(text[k] - u'0');
    }
    std::size_t end = open;
    if (!skipValue(text, end)) {
        return false;
    }
    list->start = open;
    list->end = end;
    *count = parsed;
    *countSpan = *number;
    return true;
}

bool collectExchangePlanAttributeItems(std::u16string_view text,
                                       std::vector<ValueSpan>* items) {
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findExchangePlanAttributeCollection(text, &list, &count, &countSpan)) {
        return false;
    }
    std::size_t i = list.start + 1;
    if (!skipValue(text, i) || !skipSpaces(text, i) || text[i] != u',') {
        return false;
    }
    ++i;
    if (!skipValue(text, i)) {
        return false;
    }
    for (std::uint32_t k = 0; k < count; ++k) {
        if (!skipSpaces(text, i) || text[i] != u',') {
            return false;
        }
        ++i;
        const std::optional<ValueSpan> span = nextValueSpan(text, i);
        if (!span.has_value()) {
            return false;
        }
        items->push_back(*span);
    }
    return true;
}

std::vector<std::u16string> exchangePlanReferenceTargets(
    const ExchangePlanAttributeDraft& draft) {
    if (!draft.referenceNames.empty()) {
        return draft.referenceNames;
    }
    std::vector<std::u16string> targets;
    std::size_t start = 0;
    while (start <= draft.referenceName.size()) {
        const std::size_t comma = draft.referenceName.find(u',', start);
        const std::u16string part =
            v8::base::trim(std::u16string_view(draft.referenceName)
                               .substr(start, comma == std::u16string::npos
                                                  ? std::u16string::npos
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

/// Элемент коллекции реквизитов плана обмена.  От реквизита справочника
/// отличается внешним числом `{4,…}` и хвостом `0,1,1,0` (замер 8.3.27).
std::u16string buildExchangePlanAttributeItem(const AttributeResult& attribute) {
    const std::u16string pattern = attributePattern(attribute.kind, attribute.length,
                                                    attribute.digits, attribute.fraction,
                                                    attributeTypeUuids(attribute));
    std::u16string item = u"{\r\n{4,\r\n{27,\r\n{2,\r\n{3,\r\n{1,0,";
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
    const bool composite = attribute.kind == AttributeKind::Reference &&
                           attributeTypeUuids(attribute).size() > 1;
    item += u"{0,0},0,\r\n{0},\r\n";
    item += composite ? u"{\"U\"}" : u"{\"S\",\"\"}";
    item += u",0,0,0},0,1,1,0,\r\n";
    item += u"{1,00000000-0000-0000-0000-000000000000}\r\n},0}";
    return item;
}

void fillExchangePlanReferenceNames(const std::vector<FileRow>& rows, AttributeResult* attribute) {
    for (const std::u16string& typeUuid : attribute->referenceTypeUuids) {
        std::u16string name;
        std::u16string uuid;
        if (!catalogByReferenceType(rows, typeUuid, &name, &uuid)) {
            continue;
        }
        attribute->referenceNames.push_back(name);
        if (attribute->referenceUuid.empty()) {
            attribute->referenceUuid = uuid;
        }
        if (attribute->typeText == u"СправочникСсылка") {
            attribute->typeText += u"." + name;
        }
    }
}

}  // namespace

bool listExchangePlanAttributes(const std::filesystem::path& databasePath,
                                std::u16string_view plan,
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
    if (!findExchangePlanFile(rows, plan, &objectRow, &objectText, &spans, error)) {
        return false;
    }
    std::vector<ValueSpan> items;
    if (!collectExchangePlanAttributeItems(objectText, &items)) {
        setError(error, u"Коллекция реквизитов плана обмена «" + spans.name + u"» не опознана");
        return false;
    }
    for (const ValueSpan& item : items) {
        AttributeResult attribute;
        if (parseAttributeItem(std::u16string_view(objectText).substr(item.start,
                                                                      item.end - item.start),
                               &attribute)) {
            fillExchangePlanReferenceNames(rows, &attribute);
            attributes->push_back(std::move(attribute));
        }
    }
    return true;
}

bool addExchangePlanAttribute(DatabaseEditor& editor, const ExchangePlanAttributeDraft& draft,
                              AttributeResult* result, std::u16string* error) {
    const std::u16string plan = v8::base::trim(draft.plan);
    const std::u16string name = v8::base::trim(draft.name);
    if (plan.empty()) {
        setError(error, u"Не указано имя плана обмена");
        return false;
    }
    if (!isValidObjectName(name)) {
        setError(error, u"Недопустимое имя реквизита: «" + name + u"»");
        return false;
    }
    if (isReservedCatalogAttributeName(name)) {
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
    if (!findExchangePlanFile(rows, plan, &objectRow, &objectText, &spans, error)) {
        return false;
    }
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findExchangePlanAttributeCollection(objectText, &list, &count, &countSpan)) {
        setError(error, u"В тексте плана обмена «" + spans.name + u"» нет коллекции реквизитов");
        return false;
    }
    std::vector<ValueSpan> items;
    if (!collectExchangePlanAttributeItems(objectText, &items)) {
        setError(error, u"Коллекция реквизитов плана обмена «" + spans.name + u"» не опознана");
        return false;
    }
    for (const ValueSpan& item : items) {
        AttributeResult existing;
        if (parseAttributeItem(std::u16string_view(objectText).substr(item.start,
                                                                      item.end - item.start),
                               &existing) &&
            v8::base::equalsIgnoreCase(existing.name, name)) {
            setError(error, u"Реквизит «" + name + u"» уже есть у плана обмена «" +
                                spans.name + u"»");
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
    attribute.typeText = attributeTypeText(attribute.kind, attribute.length, attribute.digits,
                                           attribute.fraction);
    if (attribute.kind == AttributeKind::Reference) {
        if (!resolveReferenceTargets(rows, exchangePlanReferenceTargets(draft), &attribute,
                                     error)) {
            return false;
        }
    }
    const std::u16string item = buildExchangePlanAttributeItem(attribute);
    std::u16string updated = objectText;
    if (count == 0) {
        const std::u16string replacement = u"{" +
                                           std::u16string(kExchangePlanAttributesCollection) +
                                           u",1,\r\n" + item + u"}";
        updated.replace(list.start, list.end - list.start, replacement);
    } else {
        const std::u16string newCount = numberText(count + 1);
        const std::ptrdiff_t delta =
            static_cast<std::ptrdiff_t>(newCount.size()) -
            static_cast<std::ptrdiff_t>(countSpan.end - countSpan.start);
        updated.replace(countSpan.start, countSpan.end - countSpan.start, newCount);
        const std::size_t close = static_cast<std::size_t>(
            static_cast<std::ptrdiff_t>(list.end - 1) + delta);
        updated.insert(close, u",\r\n" + item);
    }
    const std::vector<std::uint8_t> payload = encodePayload(updated);
    if (!replaceFileRow(editor, kStagedTable, *objectRow, v8::storage::deflateStored(payload),
                        payload.size(), error)) {
        return false;
    }
    if (!bumpStagedVersions(editor, rows, objectRow->name, error)) {
        return false;
    }
    if (result != nullptr) {
        *result = std::move(attribute);
    }
    // План обмена не должен зависеть от платформы: сразу применяем
    // CONFIGSAVE сами, включая поле таблицы _NodeNN (ADR-0043).
    return applyStagedConfiguration(editor, nullptr, error);
}

bool updateExchangePlanAttribute(DatabaseEditor& editor,
                                 const ExchangePlanAttributeUpdate& update,
                                 AttributeResult* result, std::u16string* error) {
    const std::u16string plan = v8::base::trim(update.plan);
    const std::u16string name = v8::base::trim(update.name);
    if (plan.empty() || name.empty()) {
        setError(error, u"Не указаны план обмена и имя реквизита");
        return false;
    }
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findExchangePlanFile(rows, plan, &objectRow, &objectText, &spans, error)) {
        return false;
    }
    std::vector<ValueSpan> items;
    if (!collectExchangePlanAttributeItems(objectText, &items)) {
        setError(error, u"Коллекция реквизитов плана обмена «" + spans.name + u"» не опознана");
        return false;
    }
    AttributeResult current;
    ValueSpan itemSpan;
    bool found = false;
    for (const ValueSpan& item : items) {
        AttributeResult candidate;
        if (parseAttributeItem(std::u16string_view(objectText).substr(item.start,
                                                                      item.end - item.start),
                               &candidate) &&
            v8::base::equalsIgnoreCase(candidate.name, name)) {
            current = candidate;
            itemSpan = item;
            found = true;
            break;
        }
    }
    if (!found) {
        setError(error, u"У плана обмена «" + spans.name + u"» нет реквизита «" + name + u"»");
        return false;
    }
    AttributeResult next = current;
    if (update.newName.has_value()) {
        next.name = v8::base::trim(*update.newName);
        if (!isValidObjectName(next.name)) {
            setError(error, u"Недопустимое имя реквизита: «" + next.name + u"»");
            return false;
        }
        if (isReservedCatalogAttributeName(next.name)) {
            setError(error, u"Имя «" + next.name + u"» зарезервировано платформой");
            return false;
        }
        for (const ValueSpan& other : items) {
            if (other.start == itemSpan.start) {
                continue;
            }
            AttributeResult candidate;
            if (parseAttributeItem(std::u16string_view(objectText).substr(
                                       other.start, other.end - other.start),
                                   &candidate) &&
                v8::base::equalsIgnoreCase(candidate.name, next.name)) {
                setError(error, u"Реквизит «" + next.name + u"» уже есть у плана обмена «" +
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
        ExchangePlanAttributeDraft referenceDraft;
        referenceDraft.referenceName = *update.referenceName;
        if (!resolveReferenceTargets(rows, exchangePlanReferenceTargets(referenceDraft), &next,
                                     error)) {
            return false;
        }
    }
    next.typeText = attributeTypeText(next.kind, next.length, next.digits, next.fraction);
    const std::u16string item = buildExchangePlanAttributeItem(next);
    std::u16string updated = objectText;
    updated.replace(itemSpan.start, itemSpan.end - itemSpan.start, item);
    const std::vector<std::uint8_t> payload = encodePayload(updated);
    if (!replaceFileRow(editor, kStagedTable, *objectRow, v8::storage::deflateStored(payload),
                        payload.size(), error)) {
        return false;
    }
    if (!bumpStagedVersions(editor, rows, objectRow->name, error)) {
        return false;
    }
    if (result != nullptr) {
        *result = std::move(next);
    }
    return applyStagedConfiguration(editor, nullptr, error);
}

bool removeExchangePlanAttribute(DatabaseEditor& editor, std::u16string_view plan,
                                 std::u16string_view attributeName, std::u16string* error) {
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findExchangePlanFile(rows, plan, &objectRow, &objectText, &spans, error)) {
        return false;
    }
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findExchangePlanAttributeCollection(objectText, &list, &count, &countSpan)) {
        setError(error, u"В тексте плана обмена «" + spans.name + u"» нет коллекции реквизитов");
        return false;
    }
    std::vector<ValueSpan> items;
    if (!collectExchangePlanAttributeItems(objectText, &items)) {
        setError(error, u"Коллекция реквизитов плана обмена «" + spans.name + u"» не опознана");
        return false;
    }
    std::optional<ValueSpan> target;
    for (const ValueSpan& item : items) {
        AttributeResult candidate;
        if (parseAttributeItem(std::u16string_view(objectText).substr(item.start,
                                                                      item.end - item.start),
                               &candidate) &&
            v8::base::equalsIgnoreCase(candidate.name, attributeName)) {
            target = item;
            break;
        }
    }
    if (!target.has_value()) {
        setError(error, u"У плана обмена «" + spans.name + u"» нет реквизита «" +
                            std::u16string(attributeName) + u"»");
        return false;
    }
    std::u16string replacement = u"{" + std::u16string(kExchangePlanAttributesCollection) +
                                 u"," + numberText(count > 0 ? count - 1 : 0);
    for (const ValueSpan& item : items) {
        if (item.start == target->start) {
            continue;
        }
        replacement += u",\r\n" +
                       std::u16string(objectText.substr(item.start, item.end - item.start));
    }
    replacement += u"}";
    std::u16string updated = objectText;
    updated.replace(list.start, list.end - list.start, replacement);
    const std::vector<std::uint8_t> payload = encodePayload(updated);
    if (!replaceFileRow(editor, kStagedTable, *objectRow, v8::storage::deflateStored(payload),
                        payload.size(), error)) {
        return false;
    }
    if (!bumpStagedVersions(editor, rows, objectRow->name, error)) {
        return false;
    }
    return applyStagedConfiguration(editor, nullptr, error);
}
