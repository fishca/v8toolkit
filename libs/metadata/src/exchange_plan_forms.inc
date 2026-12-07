namespace {

constexpr char16_t kExchangePlanFormsCollection[] =
    u"87c509ab-3d38-4d67-b379-aca796298578";

std::vector<std::u16string> exchangePlanFormUuids(std::u16string_view text) {
    const std::u16string marker = u"{" + std::u16string(kExchangePlanFormsCollection);
    const std::size_t markerPos = text.find(marker);
    if (markerPos == std::u16string_view::npos) {
        return {};
    }
    std::size_t i = markerPos + marker.size();
    if (i >= text.size() || text[i] != u',') {
        return {};
    }
    ++i;
    while (i < text.size() && text[i] >= u'0' && text[i] <= u'9') {
        ++i;
    }
    const std::size_t end = text.find(u'}', i);
    if (end == std::u16string_view::npos) {
        return {};
    }
    std::vector<std::u16string> result;
    while (i < end) {
        if (text[i] == u',') {
            ++i;
        }
        const std::size_t start = i;
        while (i < end && text[i] != u',') {
            ++i;
        }
        if (i > start) {
            result.emplace_back(text.substr(start, i - start));
        }
    }
    return result;
}

std::optional<std::u16string> addFormToExchangePlan(std::u16string_view text,
                                                    const std::u16string& formUuid,
                                                    std::u16string* error) {
    const std::u16string marker = u"{" + std::u16string(kExchangePlanFormsCollection);
    const std::size_t markerPos = text.find(marker);
    if (markerPos == std::u16string_view::npos) {
        setError(error, u"В тексте плана обмена нет списка форм");
        return std::nullopt;
    }
    std::size_t i = markerPos + marker.size();
    if (i >= text.size() || text[i] != u',') {
        setError(error, u"Список форм плана обмена имеет неизвестный формат");
        return std::nullopt;
    }
    ++i;
    const std::size_t countStart = i;
    while (i < text.size() && text[i] >= u'0' && text[i] <= u'9') {
        ++i;
    }
    if (i == countStart) {
        setError(error, u"В списке форм плана обмена нет счётчика");
        return std::nullopt;
    }
    const std::uint64_t count =
        std::stoull(v8::base::toUtf8(text.substr(countStart, i - countStart)));
    const std::size_t listEnd = text.find(u'}', i);
    if (listEnd == std::u16string_view::npos) {
        setError(error, u"Список форм плана обмена не закрыт");
        return std::nullopt;
    }
    std::u16string result(text);
    result.replace(countStart, i - countStart, numberText(count + 1));
    const std::size_t insertAt = result.find(u'}', countStart);
    if (insertAt == std::u16string::npos) {
        setError(error, u"Список форм плана обмена не закрыт");
        return std::nullopt;
    }
    result.insert(insertAt, u"," + formUuid);
    return result;
}

std::optional<std::u16string> removeFormFromExchangePlan(std::u16string_view text,
                                                         const std::u16string& formUuid,
                                                         std::u16string* error) {
    const std::u16string marker = u"{" + std::u16string(kExchangePlanFormsCollection);
    const std::size_t markerPos = text.find(marker);
    if (markerPos == std::u16string_view::npos) {
        setError(error, u"В тексте плана обмена нет списка форм");
        return std::nullopt;
    }
    const std::size_t open = text.rfind(u'{', markerPos);
    const std::size_t close = text.find(u'}', markerPos);
    if (open == std::u16string_view::npos || close == std::u16string_view::npos) {
        setError(error, u"Список форм плана обмена не опознан");
        return std::nullopt;
    }
    std::vector<std::u16string> forms = exchangePlanFormUuids(text);
    const auto found = std::find(forms.begin(), forms.end(), formUuid);
    if (found == forms.end()) {
        setError(error, u"Форма отсутствует в списке форм плана обмена");
        return std::nullopt;
    }
    forms.erase(found);
    std::u16string replacement = u"{" + std::u16string(kExchangePlanFormsCollection) +
                                 u"," + numberText(forms.size());
    for (const std::u16string& form : forms) {
        replacement += u"," + form;
    }
    replacement += u"}";
    std::u16string result(text);
    result.replace(open, close - open + 1, replacement);
    return result;
}

std::optional<std::u16string> exchangePlanObjectTypeUuid(std::u16string_view text) {
    const std::size_t start = text.find(u"{37,");
    if (start == std::u16string_view::npos) {
        return std::nullopt;
    }
    std::size_t i = start + 4;
    const std::size_t uuidStart = i;
    while (i < text.size() && text[i] != u',' && text[i] != u'}') {
        ++i;
    }
    if (i == uuidStart) {
        return std::nullopt;
    }
    return std::u16string(text.substr(uuidStart, i - uuidStart));
}

std::optional<std::u16string> formUuidByName(const std::vector<FileRow>& rows,
                                             const std::vector<std::u16string>& formUuids,
                                             std::u16string_view name) {
    for (const std::u16string& uuid : formUuids) {
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        const std::optional<std::u16string> candidate = formDescriptorName(*text);
        if (candidate.has_value() && v8::base::equalsIgnoreCase(*candidate, name)) {
            return uuid;
        }
    }
    return std::nullopt;
}

}  // namespace

bool listExchangePlanForms(const std::filesystem::path& databasePath, std::u16string_view plan,
                           std::vector<ExchangePlanFormInfo>* forms, std::u16string* error) {
    forms->clear();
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
    for (const std::u16string& uuid : exchangePlanFormUuids(objectText)) {
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, error);
        if (!text.has_value()) {
            return false;
        }
        DescriptorSpans descriptor;
        if (!locateDescriptor(*text, uuid, descriptor, nullptr)) {
            continue;
        }
        ExchangePlanFormInfo info;
        info.uuid = uuid;
        info.name = descriptor.name;
        info.synonym = descriptor.synonym;
        forms->push_back(std::move(info));
    }
    return true;
}

bool addExchangePlanForm(DatabaseEditor& editor, const ExchangePlanFormDraft& draft,
                         std::u16string* uuid, std::u16string* error) {
    if (uuid != nullptr) {
        uuid->clear();
    }
    const std::u16string plan = v8::base::trim(draft.plan);
    const std::u16string name = v8::base::trim(draft.name);
    if (!isValidCatalogName(name, error)) {
        return false;
    }
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* planRow = nullptr;
    std::u16string planText;
    DescriptorSpans spans;
    if (!findExchangePlanFile(rows, plan, &planRow, &planText, &spans, error)) {
        return false;
    }
    const std::vector<std::u16string> formUuids = exchangePlanFormUuids(planText);
    for (const std::u16string& formUuid : formUuids) {
        const FileRow* row = findFile(rows, formUuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, nullptr);
        const std::optional<std::u16string> existing =
            text.has_value() ? formDescriptorName(*text) : std::nullopt;
        if (existing.has_value() && v8::base::equalsIgnoreCase(*existing, name)) {
            setError(error, u"Форма «" + name + u"» уже есть у плана обмена «" + spans.name +
                                u"»");
            return false;
        }
    }
    const std::optional<std::u16string> typeUuid = exchangePlanObjectTypeUuid(planText);
    if (!typeUuid.has_value()) {
        setError(error, u"Не удалось определить UUID типа плана обмена");
        return false;
    }
    std::optional<std::u16string> sourceUuid;
    if (!draft.sourceForm.empty()) {
        sourceUuid = formUuidByName(rows, formUuids, draft.sourceForm);
        if (!sourceUuid.has_value()) {
            setError(error, u"Форма-образец «" + draft.sourceForm + u"» не найдена у плана обмена");
            return false;
        }
    }
    const std::u16string formUuid = v8::base::Guid::generate().toString();
    const std::optional<std::u16string> updatedPlan =
        addFormToExchangePlan(planText, formUuid, error);
    if (!updatedPlan.has_value()) {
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
    std::optional<std::u16string> updatedVersions = upsertVersion(*versionsText, planRow->name,
                                                                 error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    for (const std::u16string& file : {formUuid, formUuid + u".0"}) {
        updatedVersions = upsertVersion(*updatedVersions, file, error);
        if (!updatedVersions.has_value()) {
            return false;
        }
    }
    std::vector<std::uint8_t> formPayload;
    if (sourceUuid.has_value()) {
        const FileRow* source = findFile(rows, *sourceUuid + u".0");
        if (source == nullptr) {
            setError(error, u"У формы-образца нет payload");
            return false;
        }
        const std::optional<std::vector<std::uint8_t>> inflated =
            v8::storage::inflateRaw(source->stored, 64 * 1024 * 1024, error);
        if (!inflated.has_value()) {
            return false;
        }
        formPayload = *inflated;
    } else {
        formPayload.assign(std::begin(detail::kEmptyFormPayload),
                           std::end(detail::kEmptyFormPayload));
        const std::string placeholder = detail::kCatalogObjectTypePlaceholder;
        const std::string typeUtf8 = v8::base::toUtf8(*typeUuid);
        const auto found = std::search(formPayload.begin(), formPayload.end(), placeholder.begin(),
                                       placeholder.end());
        if (found == formPayload.end()) {
            setError(error, u"В шаблоне пустой формы нет UUID типа плана обмена");
            return false;
        }
        std::copy(typeUtf8.begin(), typeUtf8.end(), found);
    }
    const std::u16string descriptor =
        buildFormDescriptor(formUuid, name, draft.synonym.empty() ? name : draft.synonym);
    const std::vector<std::uint8_t> planPayload = encodePayload(*updatedPlan);
    if (!replaceFileRow(editor, kStagedTable, *planRow,
                        v8::storage::deflateStored(planPayload), planPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kStagedTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(),
                        error)) {
        return false;
    }
    const std::vector<std::uint8_t> descriptorPayload = encodePayload(descriptor);
    if (!appendFileRow(editor, kStagedTable, formUuid, u"0",
                       numberText(descriptorPayload.size()), u"0",
                       v8::storage::deflateStored(descriptorPayload), error) ||
        !appendFileRow(editor, kStagedTable, formUuid + u".0", u"0",
                       numberText(formPayload.size()), u"0",
                       v8::storage::deflateStored(formPayload), error)) {
        return false;
    }
    if (uuid != nullptr) {
        *uuid = formUuid;
    }
    // Форма сразу переносится в CONFIG: план обмена не требует платформы.
    return applyStagedConfiguration(editor, nullptr, error);
}

bool updateExchangePlanForm(DatabaseEditor& editor, const ExchangePlanFormUpdate& update,
                            std::u16string* error) {
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* planRow = nullptr;
    std::u16string planText;
    DescriptorSpans spans;
    if (!findExchangePlanFile(rows, update.plan, &planRow, &planText, &spans, error)) {
        return false;
    }
    const std::vector<std::u16string> formUuids = exchangePlanFormUuids(planText);
    const std::optional<std::u16string> target =
        formUuidByName(rows, formUuids, v8::base::trim(update.name));
    if (!target.has_value()) {
        setError(error, u"Форма «" + update.name + u"» не найдена у плана обмена");
        return false;
    }
    const FileRow* formRow = findFile(rows, *target);
    if (formRow == nullptr) {
        setError(error, u"Нет описателя формы «" + update.name + u"»");
        return false;
    }
    const std::optional<std::u16string> text = decodePayload(formRow->stored, error);
    if (!text.has_value()) {
        return false;
    }
    const std::optional<std::u16string> oldName = formDescriptorName(*text);
    const std::u16string name = update.newName.empty() ? oldName.value_or(update.name)
                                                        : v8::base::trim(update.newName);
    if (!isValidCatalogName(name, error)) {
        return false;
    }
    // Имя формы плана обязано остаться уникальным: две формы с одним именем
    // платформа выгружает как одну, и одна из них теряется (ревью v0.36.1).
    if (!v8::base::equalsIgnoreCase(name, oldName.value_or(update.name))) {
        for (const std::u16string& formUuid : formUuids) {
            if (v8::base::equalsIgnoreCase(formUuid, *target)) {
                continue;
            }
            const FileRow* other = findFile(rows, formUuid);
            if (other == nullptr) {
                continue;
            }
            const std::optional<std::u16string> otherText =
                decodePayload(other->stored, nullptr);
            if (!otherText.has_value()) {
                continue;
            }
            const std::optional<std::u16string> otherName = formDescriptorName(*otherText);
            if (otherName.has_value() && v8::base::equalsIgnoreCase(*otherName, name)) {
                setError(error, u"Форма «" + name + u"» уже есть у плана обмена");
                return false;
            }
        }
    }
    // Дескриптор правится на месте: остальные свойства и комментарий формы
    // остаются прежними, а синоним без правки не трогается.
    const std::optional<std::u16string> descriptor = updateFormDescriptor(
        *text, name, update.updateSynonym ? &update.synonym : nullptr, error);
    if (!descriptor.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> payload = encodePayload(*descriptor);
    if (!replaceFileRow(editor, kStagedTable, *formRow, v8::storage::deflateStored(payload),
                        payload.size(), error)) {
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
    const std::optional<std::u16string> updated =
        upsertVersion(*versionsText, *target, error);
    if (!updated.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updated);
    if (!replaceFileRow(editor, kStagedTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(),
                        error)) {
        return false;
    }
    return applyStagedConfiguration(editor, nullptr, error);
}

bool removeExchangePlanForm(DatabaseEditor& editor, std::u16string_view plan,
                            std::u16string_view name, std::u16string* error) {
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* planRow = nullptr;
    std::u16string planText;
    DescriptorSpans spans;
    if (!findExchangePlanFile(rows, plan, &planRow, &planText, &spans, error)) {
        return false;
    }
    const std::vector<std::u16string> formUuids = exchangePlanFormUuids(planText);
    const std::optional<std::u16string> target = formUuidByName(rows, formUuids, name);
    if (!target.has_value()) {
        setError(error, u"Форма «" + std::u16string(name) + u"» не найдена у плана обмена");
        return false;
    }
    const std::optional<std::u16string> updatedPlan =
        removeFormFromExchangePlan(planText, *target, error);
    if (!updatedPlan.has_value()) {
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
    std::optional<std::u16string> updatedVersions =
        removeVersionEntries(*versionsText, {*target, *target + u".0"}, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    updatedVersions = upsertVersion(*updatedVersions, planRow->name, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> planPayload = encodePayload(*updatedPlan);
    if (!replaceFileRow(editor, kStagedTable, *planRow,
                        v8::storage::deflateStored(planPayload), planPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kStagedTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(),
                        error)) {
        return false;
    }
    for (const std::u16string& file : {*target, *target + u".0"}) {
        const FileRow* row = findFile(rows, file);
        if (row != nullptr && !editor.deleteRecord(kStagedTable, row->record, error)) {
            return false;
        }
    }
    return applyStagedConfiguration(editor, nullptr, error);
}
