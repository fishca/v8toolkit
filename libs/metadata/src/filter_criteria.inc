namespace {

constexpr char16_t kFilterCriteriaClass[] = u"3e7bfcc0-067d-11d6-a3c7-0050bae0a776";
constexpr char16_t kFilterCriterionForms[] = u"00867c40-06b1-11d6-a3c7-0050bae0a776";
constexpr char16_t kFilterCriterionCommands[] = u"23fa3b84-220a-40e9-8331-e588bed87f7d";
/// Ссылка на поле метаданных в составе критерия (замер 8.3.27).
constexpr char16_t kFilterFieldRef[] = u"157fa490-4ce9-11d4-9415-008048da11f9";

struct CriterionType {
    std::u16string name;
    std::u16string uuid;
};

struct CriterionField {
    std::u16string name;
    std::u16string uuid;
};

bool criterionObject(const cf::TextNode& root, const cf::TextNode** object) {
    if (root.children.size() < 2 || !root.children[1].isList()) {
        return false;
    }
    const cf::TextNode& candidate = root.children[1];
    if (candidate.children.size() < 7 || !candidate.children[5].isList()) {
        return false;
    }
    *object = &candidate;
    return true;
}
bool criterionObject(const cf::TextNode& root, cf::TextNode** object) {
    const cf::TextNode* candidate = nullptr;
    if (!criterionObject(root, &candidate)) {
        return false;
    }
    *object = const_cast<cf::TextNode*>(candidate);
    return true;
}

void collectCriterionContentUuids(const cf::TextNode& node, std::vector<std::u16string>* out) {
    if (node.isList() && node.children.size() >= 3 && node.children[0].scalar() == u"#" &&
        node.children[1].scalar() == kFilterFieldRef && node.children[2].isList() &&
        node.children[2].children.size() >= 2) {
        out->push_back(node.children[2].children[1].scalar());
        return;
    }
    for (const cf::TextNode& child : node.children) {
        collectCriterionContentUuids(child, out);
    }
}

bool parseCriterionText(std::u16string_view text, FilterCriterionInfo* info,
                        std::u16string* error) {
    cf::TextNode root;
    if (!cf::parseText(text, root, nullptr)) {
        setError(error, u"Не удалось разобрать критерий отбора");
        return false;
    }
    const cf::TextNode* object = nullptr;
    if (!criterionObject(root, &object)) {
        setError(error, u"Описатель критерия отбора имеет неверную структуру");
        return false;
    }
    const cf::TextNode& properties = object->children[5];
    if (properties.children.size() < 3 || !properties.children[1].isList() ||
        properties.children[1].children.size() < 5) {
        setError(error, u"В критерии отбора нет описателя свойств");
        return false;
    }
    // У критерия описатель лежит прямо в `{2,{3,…},…}`, а не в обёртке
    // `{0,{3,…}}`, как у реквизита справочника.
    const cf::TextNode& descriptor = properties.children[1];
    if (descriptor.children.size() < 4 || !descriptor.children[1].isList() ||
        descriptor.children[1].children.size() < 3) {
        setError(error, u"В критерии отбора нет имени");
        return false;
    }
    info->uuid = descriptor.children[1].children[2].scalar();
    info->name = descriptor.children[2].scalar();
    const cf::TextNode& synonym = descriptor.children[3];
    if (synonym.isList()) {
        for (const cf::TextNode& part : synonym.children) {
            if (part.isString() && part.value != u"ru") {
                info->synonym = part.value;
            }
        }
    }
    if (descriptor.children.size() > 4) {
        info->comment = descriptor.children[4].scalar();
    }

    info->types.clear();
    const cf::TextNode& pattern = properties.children[2];
    for (std::size_t i = 1; i < pattern.children.size(); ++i) {
        const cf::TextNode& type = pattern.children[i];
        if (!type.isList() || type.children.size() < 2 || type.children[0].scalar() != u"#" ||
            type.children[1].scalar().empty()) {
            continue;
        }
        info->types.push_back(u"#" + type.children[1].scalar());
    }

    info->content.clear();
    std::vector<std::u16string> fieldUuids;
    collectCriterionContentUuids(object->children[6], &fieldUuids);
    for (const std::u16string& fieldUuid : fieldUuids) {
        info->content.push_back(u"#" + fieldUuid);
    }
    return true;
}

bool findCriterionFile(const std::vector<FileRow>& rows, std::u16string_view name,
                       const FileRow** objectRow, std::u16string* objectText,
                       DescriptorSpans* spans, std::u16string* error) {
    const FileRow* rootRow = findFile(rows, kRootFile);
    if (rootRow == nullptr) {
        setError(error, u"В базе нет применённой конфигурации (в CONFIG нет файла root)");
        return false;
    }
    const std::optional<std::u16string> rootText = decodePayload(rootRow->stored, error);
    if (!rootText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> configUuid = rootObjectUuid(*rootText);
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
        classListUuids(*configText, kFilterCriteriaClass, &listError);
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
        if (!v8::base::equalsIgnoreCase(candidate.name, name)) {
            continue;
        }
        *objectRow = row;
        *objectText = *text;
        *spans = std::move(candidate);
        return true;
    }
    setError(error, u"Критерий отбора «" + std::u16string(name) +
                        u"» не найден в применённой конфигурации");
    return false;
}

bool resolveCriterionType(const std::vector<FileRow>& rows, std::u16string_view text,
                          CriterionType* type, std::u16string* error) {
    std::u16string target = v8::base::trim(text);
    if (target.empty()) {
        setError(error, u"Не указан тип критерия отбора");
        return false;
    }
    if (target[0] == u'#') {
        type->uuid = target.substr(1);
        type->name = target;
        return !type->uuid.empty();
    }
    const auto strip = [&](std::u16string_view prefix) {
        if (target.size() >= prefix.size() &&
            v8::base::equalsIgnoreCase(std::u16string_view(target).substr(0, prefix.size()),
                                       prefix)) {
            target = v8::base::trim(std::u16string_view(target).substr(prefix.size()));
            return true;
        }
        return false;
    };
    (void)strip(u"Catalog.");
    (void)strip(u"Справочник.");
    std::u16string objectUuid;
    std::u16string canonical;
    if (!resolveCatalogReference(rows, target, &objectUuid, &type->uuid, &canonical, error)) {
        return false;
    }
    type->name = u"Catalog." + canonical;
    return true;
}

bool findCatalogAttribute(const std::vector<FileRow>& rows, std::u16string_view catalogNameValue,
                          std::u16string_view attributeName, AttributeResult* attribute,
                          std::u16string* error) {
    const FileRow* row = nullptr;
    std::u16string text;
    DescriptorSpans spans;
    if (!findCatalogFile(rows, catalogNameValue, &row, &text, &spans, error)) {
        return false;
    }
    std::vector<ValueSpan> items;
    if (!collectAttributeItems(text, &items)) {
        setError(error, u"У справочника «" + std::u16string(catalogNameValue) +
                            u"» нет коллекции реквизитов");
        return false;
    }
    for (const ValueSpan& item : items) {
        AttributeResult candidate;
        if (!parseAttributeItem(std::u16string_view(text).substr(item.start, item.end - item.start),
                                &candidate)) {
            continue;
        }
        if (v8::base::equalsIgnoreCase(candidate.name, attributeName)) {
            *attribute = std::move(candidate);
            return true;
        }
    }
    setError(error, u"Реквизит «" + std::u16string(attributeName) + u"» справочника «" +
                        std::u16string(catalogNameValue) + u"» не найден");
    return false;
}

bool fieldPathByUuid(const std::vector<FileRow>& rows, std::u16string_view fieldUuid,
                     std::u16string* path) {
    for (const FileRow& row : rows) {
        if (row.name == kVersionsFile || row.name == kRootFile) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row.stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        const std::optional<std::u16string> catalog = catalogName(*text);
        if (!catalog.has_value()) {
            continue;
        }
        std::vector<ValueSpan> items;
        if (!collectAttributeItems(*text, &items)) {
            continue;
        }
        for (const ValueSpan& item : items) {
            AttributeResult attribute;
            if (!parseAttributeItem(std::u16string_view(*text).substr(item.start,
                                                                       item.end - item.start),
                                    &attribute)) {
                continue;
            }
            if (v8::base::equalsIgnoreCase(attribute.uuid, fieldUuid)) {
                *path = u"Catalog." + *catalog + u".Attribute." + attribute.name;
                return true;
            }
        }
    }
    return false;
}

bool enrichCriterionInfo(const std::vector<FileRow>& rows, FilterCriterionInfo* info) {
    std::vector<CriterionType> types;
    for (const std::u16string& raw : info->types) {
        CriterionType type;
        if (raw.size() > 1 && raw[0] == u'#') {
            type.uuid = raw.substr(1);
            std::u16string catalog;
            std::u16string objectUuid;
            if (catalogByReferenceType(rows, type.uuid, &catalog, &objectUuid)) {
                type.name = u"Catalog." + catalog;
            } else {
                type.name = raw;
            }
        } else if (!resolveCriterionType(rows, raw, &type, nullptr)) {
            type.name = raw;
        }
        types.push_back(std::move(type));
    }
    if (!types.empty()) {
        info->types.clear();
        for (const CriterionType& type : types) {
            info->types.push_back(type.name);
        }
    }
    for (std::u16string& field : info->content) {
        if (field.size() > 1 && field[0] == u'#') {
            std::u16string path;
            if (fieldPathByUuid(rows, std::u16string_view(field).substr(1), &path)) {
                field = std::move(path);
            }
        }
    }
    return true;
}

bool resolveCriterionField(const std::vector<FileRow>& rows,
                           const std::vector<CriterionType>& types, std::u16string_view text,
                           CriterionField* field, std::u16string* error) {
    const std::u16string target = v8::base::trim(text);
    if (target.empty()) {
        setError(error, u"Пустой путь поля в составе критерия отбора");
        return false;
    }
    if (target[0] == u'#') {
        field->uuid = target.substr(1);
        field->name = target;
        return !field->uuid.empty();
    }
    std::vector<std::u16string> parts;
    std::size_t start = 0;
    while (start <= target.size()) {
        const std::size_t dot = target.find(u'.', start);
        parts.push_back(v8::base::trim(std::u16string_view(target).substr(
            start, dot == std::u16string::npos ? std::u16string::npos : dot - start)));
        if (dot == std::u16string::npos) {
            break;
        }
        start = dot + 1;
    }
    if (parts.size() != 4 ||
        (!v8::base::equalsIgnoreCase(parts[0], u"Catalog") &&
         !v8::base::equalsIgnoreCase(parts[0], u"Справочник")) ||
        !v8::base::equalsIgnoreCase(parts[2], u"Attribute")) {
        setError(error, u"Путь поля должен быть Catalog.<Справочник>.Attribute.<Реквизит>: «" +
                            target + u"»");
        return false;
    }
    AttributeResult attribute;
    if (!findCatalogAttribute(rows, parts[1], parts[3], &attribute, error)) {
        return false;
    }
    if (attribute.kind != AttributeKind::Reference) {
        setError(error, u"Поле «" + target + u"» не является ссылочным и не может входить "
                        u"в критерий отбора");
        return false;
    }
    bool matches = false;
    for (const std::u16string& typeUuid : attribute.referenceTypeUuids) {
        for (const CriterionType& criterionType : types) {
            if (v8::base::equalsIgnoreCase(typeUuid, criterionType.uuid)) {
                matches = true;
                break;
            }
        }
    }
    if (!matches) {
        setError(error, u"Тип поля «" + target + u"» не совпадает с типом критерия отбора");
        return false;
    }
    field->uuid = attribute.uuid;
    field->name = u"Catalog." + parts[1] + u".Attribute." + attribute.name;
    return true;
}

std::u16string buildCriterionContent(const std::vector<CriterionField>& fields) {
    if (fields.empty()) {
        return u"{0,0}";
    }
    std::u16string text = u"{0," + numberText(fields.size());
    for (const CriterionField& field : fields) {
        text += u",\r\n{\"#\"," + std::u16string(kFilterFieldRef) + u",{1," + field.uuid + u"}}";
    }
    text += u"\r\n}";
    return text;
}

std::u16string buildCriterionDescriptor(const std::u16string& uuid,
                                        const FilterCriterionDraft& draft,
                                        const std::vector<CriterionType>& types,
                                        const std::vector<CriterionField>& fields) {
    const std::u16string u1 = v8::base::Guid::generate().toString();
    const std::u16string u2 = v8::base::Guid::generate().toString();
    const std::u16string u3 = v8::base::Guid::generate().toString();
    const std::u16string u4 = v8::base::Guid::generate().toString();
    std::u16string text = u"{1,\r\n{14," + u1 + u"," + u2 + u"," + u3 + u"," + u4 +
                          u",\r\n{2,\r\n{3,\r\n{1,0," + uuid + u"}," + quoteString(draft.name) +
                          u",\r\n" + localizedList(draft.synonym) + u"," +
                          quoteString(draft.comment) + u",0,0," +
                          u"00000000-0000-0000-0000-000000000000,0},\r\n{\"Pattern\",\r\n";
    for (std::size_t i = 0; i < types.size(); ++i) {
        if (i != 0) {
            text += u",\r\n";
        }
        text += u"{\"#\"," + types[i].uuid + u"}";
    }
    text += u"\r\n}\r\n},\r\n" + buildCriterionContent(fields) +
            u",1,00000000-0000-0000-0000-000000000000,"
            u"00000000-0000-0000-0000-000000000000,\r\n{0},\r\n{0},\r\n{0}\r\n},2,\r\n";
    text += u"{" + std::u16string(kFilterCriterionForms) + u",0},\r\n{" +
            std::u16string(kFilterCriterionCommands) + u",0}\r\n}";
    return text;
}

bool criterionNameTaken(const std::vector<FileRow>& rows,
                        const std::vector<std::u16string>& uuids, std::u16string_view name,
                        std::u16string_view skipUuid) {
    for (const std::u16string& uuid : uuids) {
        if (v8::base::equalsIgnoreCase(uuid, skipUuid)) {
            continue;
        }
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        FilterCriterionInfo info;
        if (parseCriterionText(*text, &info, nullptr) &&
            v8::base::equalsIgnoreCase(info.name, name)) {
            return true;
        }
    }
    return false;
}

} // namespace

bool readFilterCriterion(const std::filesystem::path& databasePath, std::u16string_view name,
                         FilterCriterionInfo* info, std::u16string* error) {
    info->uuid.clear();
    info->name.clear();
    info->synonym.clear();
    info->comment.clear();
    info->types.clear();
    info->content.clear();
    std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    std::vector<FileRow> rows;
    if (currentFileTable(*database, &rows, error) == nullptr) {
        return false;
    }
    const FileRow* row = nullptr;
    std::u16string text;
    DescriptorSpans spans;
    if (!findCriterionFile(rows, name, &row, &text, &spans, error)) {
        return false;
    }
    if (!parseCriterionText(text, info, error)) {
        return false;
    }
    enrichCriterionInfo(rows, info);
    return true;
}

bool listFilterCriteria(const std::filesystem::path& databasePath,
                        std::vector<FilterCriterionInfo>* criteria, std::u16string* error) {
    criteria->clear();
    std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    std::vector<FileRow> rows;
    if (currentFileTable(*database, &rows, error) == nullptr) {
        return false;
    }
    const FileRow* rootRow = findFile(rows, kRootFile);
    if (rootRow == nullptr) {
        setError(error, u"В базе нет применённой конфигурации");
        return false;
    }
    const std::optional<std::u16string> rootText = decodePayload(rootRow->stored, error);
    if (!rootText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> configUuid = rootObjectUuid(*rootText);
    if (!configUuid.has_value()) {
        return false;
    }
    const FileRow* configRow = findFile(rows, *configUuid);
    if (configRow == nullptr) {
        setError(error, u"В конфигурации нет корневого файла");
        return false;
    }
    const std::optional<std::u16string> configText = decodePayload(configRow->stored, error);
    if (!configText.has_value()) {
        return false;
    }
    std::u16string listError;
    const std::vector<std::u16string> uuids =
        classListUuids(*configText, kFilterCriteriaClass, &listError);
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
        FilterCriterionInfo info;
        if (parseCriterionText(*text, &info, nullptr)) {
            enrichCriterionInfo(rows, &info);
            criteria->push_back(std::move(info));
        }
    }
    return true;
}

bool addFilterCriterion(DatabaseEditor& editor, const FilterCriterionDraft& draft,
                        FilterCriterionResult* result, std::u16string* error) {
    const std::u16string name = v8::base::trim(draft.name);
    if (!isValidObjectName(name)) {
        setError(error, u"Недопустимое имя критерия отбора: «" + name + u"»");
        return false;
    }
    if (!applyPendingConfigurationIfAny(editor, error)) {
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    bool configurationCreated = false;
    std::size_t bootstrappedCaches = 0;
    if (findFile(rows, kRootFile) == nullptr) {
        if (!ensureConfiguration(editor, &configurationCreated, &bootstrappedCaches, error)) {
            return false;
        }
        table = editor.findTable(kConfigTable);
        if (table == nullptr || !readFileRows(*table, rows, error)) {
            return false;
        }
    }
    std::u16string configText;
    const FileRow* configRow = nullptr;
    if (!loadConfigRowText(rows, &configText, &configRow, error)) {
        return false;
    }
    std::u16string listError;
    const std::vector<std::u16string> uuids =
        classListUuids(configText, kFilterCriteriaClass, &listError);
    if (!listError.empty()) {
        setError(error, listError);
        return false;
    }
    if (criterionNameTaken(rows, uuids, name, {})) {
        setError(error, u"Критерий отбора «" + name + u"» уже есть в конфигурации");
        return false;
    }
    std::vector<CriterionType> types;
    for (const std::u16string& typeText : draft.types) {
        CriterionType type;
        if (!resolveCriterionType(rows, typeText, &type, error)) {
            return false;
        }
        types.push_back(std::move(type));
    }
    if (types.empty()) {
        setError(error, u"Укажите хотя бы один тип критерия отбора (Catalog.<справочник>)");
        return false;
    }
    std::vector<CriterionField> fields;
    for (const std::u16string& fieldText : draft.content) {
        CriterionField field;
        if (!resolveCriterionField(rows, types, fieldText, &field, error)) {
            return false;
        }
        fields.push_back(std::move(field));
    }
    const std::u16string uuid = v8::base::Guid::generate().toString();
    FilterCriterionDraft normalized = draft;
    normalized.name = name;
    const std::u16string descriptor =
        buildCriterionDescriptor(uuid, normalized, types, fields);
    const std::optional<std::u16string> updatedConfig =
        addToClassList(configText, kFilterCriteriaClass, uuid, error);
    if (!updatedConfig.has_value()) {
        return false;
    }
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
        addVersionEntry(*versionsText, uuid, v8::base::Guid::generate().toString(), error);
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
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> descriptorPayload = encodePayload(descriptor);
    if (!appendFileRow(editor, kConfigTable, uuid, u"0", numberText(descriptorPayload.size()), u"0",
                       v8::storage::deflateStored(descriptorPayload), error)) {
        return false;
    }
    std::size_t removedCaches = bootstrappedCaches;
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

bool updateFilterCriterion(DatabaseEditor& editor, const FilterCriterionUpdate& update,
                           FilterCriterionResult* result, std::u16string* error) {
    if (!applyPendingConfigurationIfAny(editor, error)) {
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    const FileRow* row = nullptr;
    std::u16string text;
    DescriptorSpans spans;
    if (!findCriterionFile(rows, update.name, &row, &text, &spans, error)) {
        return false;
    }
    FilterCriterionInfo existing;
    if (!parseCriterionText(text, &existing, error)) {
        return false;
    }
    const std::u16string newName =
        update.newName.empty() ? existing.name : v8::base::trim(update.newName);
    if (!isValidObjectName(newName)) {
        setError(error, u"Недопустимое имя критерия отбора: «" + newName + u"»");
        return false;
    }
    std::u16string configText;
    const FileRow* configRow = nullptr;
    if (!loadConfigRowText(rows, &configText, &configRow, error)) {
        return false;
    }
    std::u16string listError;
    const std::vector<std::u16string> uuids =
        classListUuids(configText, kFilterCriteriaClass, &listError);
    if (!listError.empty()) {
        setError(error, listError);
        return false;
    }
    if (!v8::base::equalsIgnoreCase(newName, existing.name) &&
        criterionNameTaken(rows, uuids, newName, existing.uuid)) {
        setError(error, u"Критерий отбора «" + newName + u"» уже есть в конфигурации");
        return false;
    }

    std::vector<CriterionType> types;
    std::vector<CriterionField> fields;
    const std::vector<std::u16string> typeSources =
        update.updateTypes && !update.types.empty() ? update.types : existing.types;
    for (const std::u16string& typeText : typeSources) {
        CriterionType type;
        if (!resolveCriterionType(rows, typeText, &type, error)) {
            return false;
        }
        types.push_back(std::move(type));
    }
    if (types.empty()) {
        setError(error, u"Укажите хотя бы один тип критерия отбора");
        return false;
    }
    if (update.updateContent) {
        for (const std::u16string& fieldText : update.content) {
            CriterionField field;
            if (!resolveCriterionField(rows, types, fieldText, &field, error)) {
                return false;
            }
            fields.push_back(std::move(field));
        }
    }

    cf::TextNode root;
    if (!cf::parseText(text, root, nullptr)) {
        setError(error, u"Не удалось разобрать критерий отбора");
        return false;
    }
    cf::TextNode* object = nullptr;
    if (!criterionObject(root, &object)) {
        setError(error, u"Описатель критерия отбора имеет неверную структуру");
        return false;
    }
    cf::TextNode& properties = object->children[5];
    cf::TextNode& header = properties.children[1];
    header.children[2] = cf::TextNode{cf::TextNode::Kind::String, newName, {}};
    if (update.updateSynonym) {
        cf::TextNode localized;
        if (parseText(localizedList(update.synonym), localized, nullptr)) {
            header.children[3] = localized;
        }
    }
    if (update.updateComment) {
        header.children[4] = cf::TextNode{cf::TextNode::Kind::String, update.comment, {}};
    }
    if (update.updateTypes) {
        cf::TextNode pattern;
        std::u16string patternText = u"{\"Pattern\"";
        for (const CriterionType& type : types) {
            patternText += u",\r\n{\"#\"," + type.uuid + u"}";
        }
        patternText += u"}";
        if (parseText(patternText, pattern, nullptr)) {
            properties.children[2] = pattern;
        }
    }
    if (update.updateContent) {
        cf::TextNode content;
        if (parseText(buildCriterionContent(fields), content, nullptr)) {
            object->children[6] = content;
        }
    }
    std::u16string descriptor = serializeTextNode(root);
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
        bumpVersionEntry(*versionsText, existing.uuid, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> descriptorPayload = encodePayload(descriptor);
    if (!replaceFileRow(editor, kConfigTable, *row,
                        v8::storage::deflateStored(descriptorPayload), descriptorPayload.size(),
                        error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(), error)) {
        return false;
    }
    std::size_t removedCaches = 0;
    if (!resetStructuralCaches(editor, &removedCaches, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = existing.uuid;
        result->name = newName;
        result->cachesReset = removedCaches;
    }
    return true;
}

bool removeFilterCriterion(DatabaseEditor& editor, std::u16string_view name,
                           std::u16string* error) {
    if (!applyPendingConfigurationIfAny(editor, error)) {
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    const FileRow* row = nullptr;
    std::u16string text;
    DescriptorSpans spans;
    if (!findCriterionFile(rows, name, &row, &text, &spans, error)) {
        return false;
    }
    FilterCriterionInfo info;
    if (!parseCriterionText(text, &info, error)) {
        return false;
    }
    std::u16string configText;
    const FileRow* configRow = nullptr;
    if (!loadConfigRowText(rows, &configText, &configRow, error)) {
        return false;
    }
    const std::optional<std::u16string> updatedConfig =
        removeFromClassList(configText, kFilterCriteriaClass, info.uuid, error);
    if (!updatedConfig.has_value()) {
        return false;
    }
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    VersionsFile versions;
    if (!readVersions(*versionsText, versions, error)) {
        return false;
    }
    versions.files.erase(
        std::remove_if(versions.files.begin(), versions.files.end(),
                       [&](const std::pair<std::u16string, std::u16string>& entry) {
                           return v8::base::equalsIgnoreCase(entry.first, info.uuid);
                       }),
        versions.files.end());
    const std::u16string updatedVersions = writeVersions(versions);
    const std::vector<std::uint8_t> configPayload = encodePayload(*updatedConfig);
    if (!replaceFileRow(editor, kConfigTable, *configRow,
                        v8::storage::deflateStored(configPayload), configPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(), error)) {
        return false;
    }
    if (!editor.deleteRecord(kConfigTable, row->record, error)) {
        return false;
    }
    std::size_t removedCaches = 0;
    return resetStructuralCaches(editor, &removedCaches, error);
}
