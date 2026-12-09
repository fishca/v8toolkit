/// Формы документа: коллекция `fb880e93-47d7-4127-9357-a20e69c17545`.
///
/// Платформа хранит формы документа так же, как у справочника и плана обмена:
/// список UUID в описателе (`{fb880e93-…,<count>,<uuid>,…}`) и по паре файлов
/// в `CONFIG` на каждую форму — `<uuid>` (описатель `{1,{0,{13,…}}}`) и
/// `<uuid>.0` (payload управляемой формы с UUID типа документа).  Документ
/// пишется нативно и применяет конфигурацию сам (ADR-0115), поэтому форма
/// сразу переносится в `CONFIG` (ADR-0165).

namespace {

constexpr char16_t kDocumentFormsCollection[] =
    u"fb880e93-47d7-4127-9357-a20e69c17545";

/// UUID форм из списка коллекции описателя документа.
std::vector<std::u16string> documentFormUuids(std::u16string_view text) {
    const std::u16string marker = u"{" + std::u16string(kDocumentFormsCollection);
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

/// Добавляет UUID формы в список коллекции описателя документа: счётчик после
/// GUID коллекции увеличивается на единицу, UUID вставляется перед закрывающей
/// скобкой списка.
std::optional<std::u16string> addFormToDocument(std::u16string_view text,
                                                const std::u16string& formUuid,
                                                std::u16string* error) {
    const std::u16string marker = u"{" + std::u16string(kDocumentFormsCollection);
    const std::size_t markerPos = text.find(marker);
    if (markerPos == std::u16string_view::npos) {
        setError(error, u"В тексте документа нет списка форм");
        return std::nullopt;
    }
    std::size_t i = markerPos + marker.size();
    if (i >= text.size() || text[i] != u',') {
        setError(error, u"Список форм документа имеет неизвестный формат");
        return std::nullopt;
    }
    ++i;
    const std::size_t countStart = i;
    while (i < text.size() && text[i] >= u'0' && text[i] <= u'9') {
        ++i;
    }
    if (i == countStart) {
        setError(error, u"В списке форм документа нет счётчика");
        return std::nullopt;
    }
    const std::uint64_t count =
        std::stoull(v8::base::toUtf8(text.substr(countStart, i - countStart)));
    const std::size_t listEnd = text.find(u'}', i);
    if (listEnd == std::u16string_view::npos) {
        setError(error, u"Список форм документа не закрыт");
        return std::nullopt;
    }
    std::u16string result(text);
    result.replace(countStart, i - countStart, numberText(count + 1));
    const std::size_t insertAt = result.find(u'}', countStart);
    if (insertAt == std::u16string::npos) {
        setError(error, u"Список форм документа не закрыт");
        return std::nullopt;
    }
    result.insert(insertAt, u"," + formUuid);
    return result;
}

/// Убирает UUID формы из списка коллекции и пересобирает элемент целиком.
std::optional<std::u16string> removeFormFromDocument(std::u16string_view text,
                                                     const std::u16string& formUuid,
                                                     std::u16string* error) {
    const std::u16string marker = u"{" + std::u16string(kDocumentFormsCollection);
    const std::size_t markerPos = text.find(marker);
    if (markerPos == std::u16string_view::npos) {
        setError(error, u"В тексте документа нет списка форм");
        return std::nullopt;
    }
    const std::size_t close = text.find(u'}', markerPos);
    if (close == std::u16string_view::npos) {
        setError(error, u"Список форм документа не опознан");
        return std::nullopt;
    }
    std::vector<std::u16string> forms = documentFormUuids(text);
    const auto found = std::find(forms.begin(), forms.end(), formUuid);
    if (found == forms.end()) {
        setError(error, u"Форма отсутствует в списке форм документа");
        return std::nullopt;
    }
    forms.erase(found);
    std::u16string replacement =
        marker + u"," + numberText(forms.size());
    for (const std::u16string& form : forms) {
        replacement += u"," + form;
    }
    replacement += u"}";
    std::u16string result(text);
    result.replace(markerPos, close - markerPos + 1, replacement);
    return result;
}

/// UUID типа объекта документа — первый UUID заголовка `{40,…}` описателя.
/// Он записан в payload формы в типе реквизита «Объект»
/// (`cfg:DocumentObject.<имя>`), как у справочника (`{57,…}`) и плана (`{37,…}`).
std::optional<std::u16string> documentObjectTypeUuid(std::u16string_view text) {
    cf::TextNode root;
    if (!cf::parseText(text, root, nullptr) || root.children.size() < 2) {
        return std::nullopt;
    }
    const cf::TextNode& header = root.children[1];
    if (!header.isList() || header.children.size() < 2 ||
        header.children[0].scalar() != u"40") {
        return std::nullopt;
    }
    const std::u16string uuid = header.children[1].scalar();
    if (uuid.empty()) {
        return std::nullopt;
    }
    return uuid;
}

/// UUID формы документа по имени: имена одинаковых форм у разных документов
/// допустимы, поэтому поиск идёт только по списку форм этого документа.
std::optional<std::u16string> documentFormUuidByName(
    const std::vector<FileRow>& rows, const std::vector<std::u16string>& formUuids,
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

} // namespace

bool listDocumentForms(const std::filesystem::path& databasePath, std::u16string_view document,
                       std::vector<DocumentFormInfo>* forms, std::u16string* error) {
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
    if (!findDocumentFile(rows, document, &objectRow, &objectText, &spans, error)) {
        return false;
    }
    for (const std::u16string& uuid : documentFormUuids(objectText)) {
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
        DocumentFormInfo info;
        info.uuid = uuid;
        info.name = descriptor.name;
        info.synonym = descriptor.synonym;
        forms->push_back(std::move(info));
    }
    return true;
}

bool addDocumentForm(DatabaseEditor& editor, const DocumentFormDraft& draft,
                     std::u16string* uuid, std::u16string* error) {
    if (uuid != nullptr) {
        uuid->clear();
    }
    const std::u16string document = v8::base::trim(draft.document);
    const std::u16string name = v8::base::trim(draft.name);
    if (!isValidObjectName(name)) {
        setError(error, u"Недопустимое имя формы: «" + name +
                            u"» (разрешены буквы, цифры и _, первым символом не цифра)");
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
    const std::vector<std::u16string> formUuids = documentFormUuids(objectText);
    for (const std::u16string& formUuid : formUuids) {
        const FileRow* row = findFile(rows, formUuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, nullptr);
        const std::optional<std::u16string> existing =
            text.has_value() ? formDescriptorName(*text) : std::nullopt;
        if (existing.has_value() && v8::base::equalsIgnoreCase(*existing, name)) {
            setError(error, u"Форма «" + name + u"» уже есть у документа «" + spans.name +
                                u"»");
            return false;
        }
    }
    const std::optional<std::u16string> typeUuid = documentObjectTypeUuid(objectText);
    if (!typeUuid.has_value()) {
        setError(error, u"Не удалось определить UUID типа документа «" + spans.name + u"»");
        return false;
    }
    std::optional<std::u16string> sourceUuid;
    if (!draft.sourceForm.empty()) {
        sourceUuid = documentFormUuidByName(rows, formUuids, draft.sourceForm);
        if (!sourceUuid.has_value()) {
            setError(error, u"Форма-образец «" + draft.sourceForm +
                                u"» не найдена у документа «" + spans.name + u"»");
            return false;
        }
    }
    const std::u16string formUuid = v8::base::Guid::generate().toString();
    const std::optional<std::u16string> updatedDocument =
        addFormToDocument(objectText, formUuid, error);
    if (!updatedDocument.has_value()) {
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
        upsertVersion(*versionsText, objectRow->name, error);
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
        // Пустая форма собирается из платформенного шаблона; заменяется только
        // UUID типа «Объект» — иначе реквизит ссылался бы на справочник.
        formPayload.assign(std::begin(detail::kEmptyFormPayload),
                           std::end(detail::kEmptyFormPayload));
        const std::string placeholder = detail::kCatalogObjectTypePlaceholder;
        const std::string typeUtf8 = v8::base::toUtf8(*typeUuid);
        const auto found = std::search(formPayload.begin(), formPayload.end(), placeholder.begin(),
                                       placeholder.end());
        if (found == formPayload.end()) {
            setError(error, u"В шаблоне пустой формы нет UUID типа объекта");
            return false;
        }
        std::copy(typeUtf8.begin(), typeUtf8.end(), found);
    }
    const std::u16string descriptor =
        buildFormDescriptor(formUuid, name, draft.synonym.empty() ? name : draft.synonym);
    const std::vector<std::uint8_t> documentPayload = encodePayload(*updatedDocument);
    if (!replaceFileRow(editor, kStagedTable, *objectRow,
                        v8::storage::deflateStored(documentPayload), documentPayload.size(),
                        error)) {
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
    // Документ не зависит от платформы: форма сразу переносится в CONFIG.
    return applyStagedConfiguration(editor, nullptr, error);
}

bool updateDocumentForm(DatabaseEditor& editor, const DocumentFormUpdate& update,
                        std::u16string* error) {
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findDocumentFile(rows, v8::base::trim(update.document), &objectRow, &objectText, &spans,
                          error)) {
        return false;
    }
    const std::vector<std::u16string> formUuids = documentFormUuids(objectText);
    const std::optional<std::u16string> target =
        documentFormUuidByName(rows, formUuids, v8::base::trim(update.name));
    if (!target.has_value()) {
        setError(error, u"Форма «" + update.name + u"» не найдена у документа «" + spans.name +
                            u"»");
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
    if (!isValidObjectName(name)) {
        setError(error, u"Недопустимое имя формы: «" + name +
                            u"» (разрешены буквы, цифры и _, первым символом не цифра)");
        return false;
    }
    // Имя формы документа обязано остаться уникальным: две формы с одним
    // именем платформа выгружает как одну, и одна из них теряется.
    if (!v8::base::equalsIgnoreCase(name, oldName.value_or(update.name))) {
        for (const std::u16string& formUuid : formUuids) {
            if (v8::base::equalsIgnoreCase(formUuid, *target)) {
                continue;
            }
            const FileRow* other = findFile(rows, formUuid);
            if (other == nullptr) {
                continue;
            }
            const std::optional<std::u16string> otherText = decodePayload(other->stored, nullptr);
            if (!otherText.has_value()) {
                continue;
            }
            const std::optional<std::u16string> otherName = formDescriptorName(*otherText);
            if (otherName.has_value() && v8::base::equalsIgnoreCase(*otherName, name)) {
                setError(error, u"Форма «" + name + u"» уже есть у документа «" + spans.name +
                                    u"»");
                return false;
            }
        }
    }
    // Дескриптор правится на месте: остальные свойства формы не трогаются.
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
    if (!bumpStagedVersions(editor, rows, *target, error)) {
        return false;
    }
    return applyStagedConfiguration(editor, nullptr, error);
}

bool removeDocumentForm(DatabaseEditor& editor, std::u16string_view document,
                        std::u16string_view name, std::u16string* error) {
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
    const std::vector<std::u16string> formUuids = documentFormUuids(objectText);
    const std::optional<std::u16string> target = documentFormUuidByName(rows, formUuids, name);
    if (!target.has_value()) {
        setError(error, u"Форма «" + std::u16string(name) + u"» не найдена у документа «" +
                            spans.name + u"»");
        return false;
    }
    const std::optional<std::u16string> updatedDocument =
        removeFormFromDocument(objectText, *target, error);
    if (!updatedDocument.has_value()) {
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
    updatedVersions = upsertVersion(*updatedVersions, objectRow->name, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> documentPayload = encodePayload(*updatedDocument);
    if (!replaceFileRow(editor, kStagedTable, *objectRow,
                        v8::storage::deflateStored(documentPayload), documentPayload.size(),
                        error)) {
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
