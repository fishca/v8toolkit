namespace {

constexpr char16_t kExchangePlanCommandsCollection[] =
    u"d5207c64-11d5-4d46-bba2-55b7b07ff4eb";

/// Элемент команды плана обмена (замер 8.3.27).  UUID команды встречается
/// дважды: в паре `{2,uuid,typeUuid}` и в описателе `{3,{1,0,uuid},…}`.
std::u16string buildExchangePlanCommandItem(const std::u16string& uuid,
                                            const std::u16string& name,
                                            const std::u16string& synonym,
                                            const std::u16string& comment) {
    const std::u16string typeUuid = v8::base::Guid::generate().toString();
    const std::u16string pictureUuid = v8::base::Guid::generate().toString();
    std::u16string item;
    item += u"{\r\n{0,\r\n{0,0,0,\r\n{1,\r\n";
    item += u"{2," + uuid + u"," + typeUuid + u"},\r\n";
    item += u"{9,\r\n";
    item += u"{4,0,\r\n{0},\"\",-1,-1,1,0,\"\"},3,\r\n";
    item += u"{0},1,\r\n";
    item += u"{0,0,0},0,\r\n";
    item += u"{1," + pictureUuid + u"},\r\n";
    item += u"{\"Pattern\"},\r\n";
    item += u"{3,\r\n{1,0," + uuid + u"}," + quoteString(name) + u",\r\n" +
            localizedList(synonym) + u"," + quoteString(comment) +
            u",0,0,00000000-0000-0000-0000-000000000000,0},\r\n";
    item += u"0,0,0}\r\n}\r\n}\r\n},0}";
    return item;
}

bool collectPlanCommandItems(std::u16string_view text, std::vector<ValueSpan>* items) {
    return collectPlanCollectionItems(text, kExchangePlanCommandsCollection, items);
}

const cf::TextNode* findCommandDescriptor(const cf::TextNode& node, std::size_t depth) {
    if (depth > 12 || !node.isList()) {
        return nullptr;
    }
    if (node.children.size() >= 4 && node.children[0].scalar() == u"3" &&
        node.children[1].isList() && node.children[1].children.size() >= 3 &&
        node.children[1].children[0].scalar() == u"1" &&
        node.children[1].children[1].scalar() == u"0") {
        return &node;
    }
    for (const cf::TextNode& child : node.children) {
        if (const cf::TextNode* found = findCommandDescriptor(child, depth + 1)) {
            return found;
        }
    }
    return nullptr;
}

bool previewPlanCommand(std::u16string_view item, ExchangePlanCommandInfo* info) {
    cf::TextNode root;
    if (!cf::parseText(item, root, nullptr)) {
        return false;
    }
    const cf::TextNode* descriptor = findCommandDescriptor(root, 0);
    if (descriptor == nullptr || descriptor->children.size() < 5 ||
        !descriptor->children[1].isList() || descriptor->children[1].children.size() < 3) {
        return false;
    }
    info->uuid = descriptor->children[1].children[2].scalar();
    info->name = descriptor->children[2].scalar();
    const cf::TextNode& synonym = descriptor->children[3];
    if (synonym.isList()) {
        for (const cf::TextNode& part : synonym.children) {
            if (part.isString() && part.value != u"ru") {
                info->synonym = part.value;
            }
        }
    }
    info->comment = descriptor->children[4].scalar();
    return !info->name.empty();
}

std::optional<std::u16string> addItemToPlanCollection(std::u16string_view planText,
                                                      std::u16string_view collection,
                                                      const std::u16string& item,
                                                      std::u16string* error) {
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findCollectionByGuid(planText, collection, &list, &count, &countSpan)) {
        setError(error, u"В тексте плана обмена нет коллекции");
        return std::nullopt;
    }
    std::u16string updated(planText);
    if (count == 0) {
        updated.replace(list.start, list.end - list.start,
                        u"{" + std::u16string(collection) + u",1,\r\n" + item + u"}");
        return updated;
    }
    const std::u16string newCount = numberText(count + 1);
    const std::ptrdiff_t delta = static_cast<std::ptrdiff_t>(newCount.size()) -
                                 static_cast<std::ptrdiff_t>(countSpan.end - countSpan.start);
    updated.replace(countSpan.start, countSpan.end - countSpan.start, newCount);
    const std::size_t close = static_cast<std::size_t>(
        static_cast<std::ptrdiff_t>(list.end - 1) + delta);
    updated.insert(close, u",\r\n" + item);
    return updated;
}

}  // namespace

bool listExchangePlanCommands(const std::filesystem::path& databasePath,
                              std::u16string_view plan,
                              std::vector<ExchangePlanCommandInfo>* commands,
                              std::u16string* error) {
    commands->clear();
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
    std::vector<ValueSpan> items;
    if (!collectPlanCommandItems(planText, &items)) {
        return true;
    }
    for (const ValueSpan& item : items) {
        ExchangePlanCommandInfo info;
        if (previewPlanCommand(
                std::u16string_view(planText).substr(item.start, item.end - item.start),
                &info)) {
            commands->push_back(std::move(info));
        }
    }
    return true;
}

bool addExchangePlanCommand(DatabaseEditor& editor, const ExchangePlanCommandDraft& draft,
                            std::u16string* uuid, std::u16string* error) {
    if (uuid != nullptr) {
        uuid->clear();
    }
    const std::u16string plan = v8::base::trim(draft.plan);
    const std::u16string name = v8::base::trim(draft.name);
    if (!isValidObjectName(name)) {
        setError(error, u"Недопустимое имя команды: «" + name + u"»");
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
    collectPlanCommandItems(planText, &items);
    for (const ValueSpan& item : items) {
        ExchangePlanCommandInfo existing;
        if (previewPlanCommand(
                std::u16string_view(planText).substr(item.start, item.end - item.start),
                &existing) &&
            v8::base::equalsIgnoreCase(existing.name, name)) {
            setError(error, u"Команда «" + name + u"» уже есть у плана обмена");
            return false;
        }
    }
    const std::u16string commandUuid = v8::base::Guid::generate().toString();
    const std::u16string item =
        buildExchangePlanCommandItem(commandUuid, name, v8::base::trim(draft.synonym),
                                     draft.comment);
    const std::optional<std::u16string> updated =
        addItemToPlanCollection(planText, kExchangePlanCommandsCollection, item, error);
    if (!updated.has_value()) {
        return false;
    }
    if (!commitExchangePlanText(editor, rows, *planRow, *updated, error)) {
        return false;
    }
    if (uuid != nullptr) {
        *uuid = commandUuid;
    }
    return true;
}

bool updateExchangePlanCommand(DatabaseEditor& editor, const ExchangePlanCommandUpdate& update,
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
    if (!findExchangePlanFile(rows, update.plan, &planRow, &planText, &spans, error)) {
        return false;
    }
    std::vector<ValueSpan> items;
    collectPlanCommandItems(planText, &items);
    std::optional<ValueSpan> found;
    ExchangePlanCommandInfo old;
    for (const ValueSpan& item : items) {
        ExchangePlanCommandInfo candidate;
        if (previewPlanCommand(
                std::u16string_view(planText).substr(item.start, item.end - item.start),
                &candidate) &&
            v8::base::equalsIgnoreCase(candidate.name, update.name)) {
            found = item;
            old = std::move(candidate);
            break;
        }
    }
    if (!found.has_value()) {
        setError(error, u"Команда «" + update.name + u"» не найдена");
        return false;
    }
    const std::u16string name = update.newName.empty() ? old.name : v8::base::trim(update.newName);
    if (!isValidObjectName(name)) {
        setError(error, u"Недопустимое имя команды: «" + name + u"»");
        return false;
    }
    const std::u16string synonym = update.updateSynonym ? update.synonym : old.synonym;
    const std::u16string comment = update.updateComment ? update.comment : old.comment;
    const std::u16string item = buildExchangePlanCommandItem(old.uuid, name, synonym, comment);
    std::u16string updated = planText;
    updated.replace(found->start, found->end - found->start, item);
    return commitExchangePlanText(editor, rows, *planRow, updated, error);
}

bool removeExchangePlanCommand(DatabaseEditor& editor, std::u16string_view plan,
                               std::u16string_view name, std::u16string* error) {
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
    if (!findCollectionByGuid(planText, kExchangePlanCommandsCollection, &list, &count,
                              &countSpan)) {
        setError(error, u"В тексте плана обмена нет коллекции команд");
        return false;
    }
    std::vector<ValueSpan> items;
    collectPlanCommandItems(planText, &items);
    std::optional<ValueSpan> found;
    for (const ValueSpan& item : items) {
        ExchangePlanCommandInfo candidate;
        if (previewPlanCommand(
                std::u16string_view(planText).substr(item.start, item.end - item.start),
                &candidate) &&
            v8::base::equalsIgnoreCase(candidate.name, name)) {
            found = item;
            break;
        }
    }
    if (!found.has_value()) {
        setError(error, u"Команда «" + std::u16string(name) + u"» не найдена");
        return false;
    }
    const std::u16string updated =
        eraseCollectionItem(planText, *found, countSpan, count, list.end);
    return commitExchangePlanText(editor, rows, *planRow, updated, error);
}

namespace {

std::optional<std::u16string> commandUuidByName(std::u16string_view planText,
                                                std::u16string_view name) {
    std::vector<ValueSpan> items;
    if (!collectPlanCommandItems(planText, &items)) {
        return std::nullopt;
    }
    for (const ValueSpan& item : items) {
        ExchangePlanCommandInfo info;
        if (previewPlanCommand(planText.substr(item.start, item.end - item.start), &info) &&
            v8::base::equalsIgnoreCase(info.name, name)) {
            return info.uuid;
        }
    }
    return std::nullopt;
}

}  // namespace

bool readExchangePlanCommandModule(const std::filesystem::path& databasePath,
                                  std::u16string_view plan, std::u16string_view command,
                                  std::u16string* text, bool* present,
                                  std::u16string* error) {
    if (text != nullptr) {
        text->clear();
    }
    if (present != nullptr) {
        *present = false;
    }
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
    const std::optional<std::u16string> uuid = commandUuidByName(planText, command);
    if (!uuid.has_value()) {
        setError(error, u"Команда плана «" + std::u16string(command) + u"» не найдена");
        return false;
    }
    const std::u16string elementName = *uuid + u".2";
    const FileRow* moduleRow = findFile(rows, elementName);
    if (moduleRow == nullptr) {
        return true;
    }
    if (present != nullptr) {
        *present = true;
    }
    const std::optional<std::vector<std::uint8_t>> payload =
        v8::storage::inflateRaw(moduleRow->stored, v8::storage::kDefaultInflateLimit, error);
    if (!payload.has_value()) {
        return false;
    }
    const std::optional<std::u16string> moduleText = decodeModulePayload(*payload);
    if (!moduleText.has_value()) {
        setError(error, u"Не удалось прочитать текст элемента " + elementName);
        return false;
    }
    if (text != nullptr) {
        *text = *moduleText;
    }
    return true;
}

bool updateExchangePlanCommandModule(DatabaseEditor& editor, std::u16string_view plan,
                                    std::u16string_view command, std::u16string_view text,
                                    ModuleUpdateResult* result, std::u16string* error) {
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
    const FileRow* planRow = nullptr;
    std::u16string planText;
    DescriptorSpans spans;
    if (!findExchangePlanFile(rows, plan, &planRow, &planText, &spans, error)) {
        return false;
    }
    const std::optional<std::u16string> uuid = commandUuidByName(planText, command);
    if (!uuid.has_value()) {
        setError(error, u"Команда плана «" + std::u16string(command) + u"» не найдена");
        return false;
    }
    const std::u16string elementName = *uuid + u".2";
    const FileRow* moduleRow = findFile(rows, elementName);
    if (moduleRow == nullptr) {
        const auto sameName = std::count_if(rows.begin(), rows.end(), [&](const FileRow& row) {
            return row.name == elementName;
        });
        if (sameName != 0) {
            setError(error, u"Файл " + elementName + u" встречается в CONFIG несколько раз");
            return false;
        }
    }

    std::vector<std::uint8_t> info = textWithBom(kModuleInfoDefault);
    if (moduleRow != nullptr) {
        const std::optional<std::vector<std::uint8_t>> payload =
            v8::storage::inflateRaw(moduleRow->stored, v8::storage::kDefaultInflateLimit, error);
        if (!payload.has_value()) {
            return false;
        }
        info = moduleInfoBytes(*payload);
    }

    std::vector<v8::storage::ContainerWriteElement> elements;
    elements.push_back(v8::storage::ContainerWriteElement{
        std::u16string(kModuleInfoElement), std::move(info), false});
    elements.push_back(v8::storage::ContainerWriteElement{
        std::u16string(kModuleTextElement), textWithBom(text), false});
    std::u16string containerError;
    const std::vector<std::uint8_t> container =
        v8::storage::buildContainer(v8::storage::ContainerFormat::Format15, elements, &containerError);
    if (container.empty()) {
        setError(error, u"Не удалось собрать контейнер модуля: " + containerError);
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
    const bool haveVersion =
        readVersions(*versionsText, versions, nullptr) &&
        std::any_of(versions.files.begin(), versions.files.end(),
                    [&](const auto& entry) { return entry.first == elementName; });
    const std::optional<std::u16string> updatedVersions =
        haveVersion ? bumpVersionEntry(*versionsText, elementName, error)
                    : addVersionEntry(*versionsText, elementName, v8::base::Guid::generate().toString(),
                                      error);
    if (!updatedVersions.has_value()) {
        return false;
    }

    const std::vector<std::uint8_t> stored = v8::storage::deflateStored(container);
    const bool created = moduleRow == nullptr;
    if (created) {
        if (!appendFileRow(editor, kConfigTable, elementName, u"0", numberText(container.size()),
                           u"0", stored, error)) {
            return false;
        }
    } else if (!replaceFileRow(editor, kConfigTable, *moduleRow, stored, container.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(), error)) {
        return false;
    }
    if (result != nullptr) {
        result->elementName = elementName;
        result->text = std::u16string(text);
        result->created = created;
        result->cachesReset = 0;
    }
    return true;
}
