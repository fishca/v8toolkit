namespace {

/// Коллекция «Подписки на события» (замер 8.3.27 и разбор конфигурации БП).
constexpr char16_t kEventSubscriptionsClass[] = u"4e828da6-0f44-4b5b-b1c0-a2b3cfe7bdcc";
constexpr char16_t kCommonModulesClass[] = u"0fe48980-252d-11d6-a3c7-0050bae0a776";

/// Наборы типов, которые 1С хранит в `Source` как `cfg:<Имя>`, а в описателе
/// как uuid класса, а не как uuid объекта или ссылки.
struct EventTypeSet {
    const char16_t* name;
    const char16_t* uuid;
};
constexpr EventTypeSet kEventTypeSets[] = {
    {u"ConstantObject", u"0195e80c-b157-11d4-9435-004095e12fc7"},
    {u"CatalogObject", u"cf4abea6-37b2-11d4-940f-008048da11f9"},
    {u"DocumentObject", u"061d872a-5787-460e-95ac-ed74ea3a3e84"},
    {u"DocumentJournalObject", u"4612bd75-71b7-4a5c-8cc5-2b0b65f9fa0d"},
    {u"EnumObject", u"f6a80749-5ad7-400b-8519-39dc5dff2542"},
    {u"ReportObject", u"631b75a0-29e2-11d6-a3c7-0050bae0a776"},
    {u"DataProcessorObject", u"bf845118-327b-4682-b5c6-285d2a0eb296"},
    {u"ExchangePlanObject", u"857c4a91-e5f4-4fac-86ec-787626f1c108"},
    {u"ChartOfAccountsObject", u"238e7e88-3c5f-48b2-8a3b-81ebbecb20ed"},
    {u"ChartOfCharacteristicTypesObject", u"82a1b659-b220-4d94-a9bd-14d757b95a48"},
    {u"ChartOfCalculationTypesObject", u"30b100d6-b29f-47ac-aec7-cb8ca8a54767"},
    {u"InformationRegisterObject", u"13134201-f60b-11d5-a3c7-0050bae0a776"},
    {u"AccumulationRegisterObject", u"b64d9a40-1642-11d6-a3c7-0050bae0a776"},
    {u"AccountingRegisterObject", u"2deed9b8-0056-4ffe-a473-c20a6c32a0bc"},
    {u"CalculationRegisterObject", u"f2de87a8-64e5-45eb-a22d-b3aedab050e7"},
    {u"SequenceObject", u"bc587f20-35d9-11d6-a3c7-0050bae0a776"},
    {u"BusinessProcessObject", u"fcd3404e-1523-48ce-9bc0-ecdb822684a1"},
    {u"TaskObject", u"3e63355c-1378-4953-be9b-1deb5fb6bec5"},
};

/// Виды объектов, которые можно указать в источнике подписки.  Маркер — это
/// первое число заголовка описателя (`{57,…}` у справочника, `{40,…}` у
/// документа); по нему восстанавливается вид при чтении.
struct EventObjectKind {
    const char16_t* prefix;
    const char16_t* classId;
    const char16_t* marker;
};
constexpr EventObjectKind kEventObjectKinds[] = {
    {u"Catalog", u"cf4abea6-37b2-11d4-940f-008048da11f9", u"57"},
    {u"Document", u"061d872a-5787-460e-95ac-ed74ea3a3e84", u"40"},
};

/// События подписки: в XML пишется короткое имя, в CONFIG — имя события и
/// русское представление, разделённые подчёркиванием (замер 8.3.27).
struct EventOption {
    const char16_t* name;
    const char16_t* internal;
};
constexpr EventOption kEventOptions[] = {
    {u"BeforeWrite", u"BeforeWrite_ПередЗаписью"},
    {u"OnWrite", u"OnWrite_ПриЗаписи"},
    {u"BeforeDelete", u"BeforeDelete_ПередУдалением"},
    {u"Posting", u"Posting_ОбработкаПроведения"},
    {u"UndoPosting", u"UndoPosting_ОбработкаУдаленияПроведения"},
    {u"Filling", u"Filling_ОбработкаЗаполнения"},
    {u"FillCheckProcessing", u"FillCheckProcessing_ОбработкаПроверкиЗаполнения"},
    {u"FormGetProcessing", u"FormGetProcessing_ОбработкаПолученияФормы"},
    {u"OnCopy", u"OnCopy_ПриКопировании"},
    {u"OnSetNewNumber", u"OnSetNewNumber_ПриУстановкеНовогоНомера"},
    {u"OnSetNewCode", u"OnSetNewCode_ПриУстановкеНовогоКода"},
    {u"PresentationGetProcessing",
     u"PresentationGetProcessing_ОбработкаПолученияПредставления"},
    {u"PresentationFieldsGetProcessing",
     u"PresentationFieldsGetProcessing_ОбработкаПолученияПолейПредставления"},
    {u"OnSendDataToMaster", u"OnSendDataToMaster_ПриОтправкеДанныхГлавному"},
    {u"OnSendDataToSlave", u"OnSendDataToSlave_ПриОтправкеДанныхПодчиненному"},
    {u"OnSendNodeDataToSlave",
     u"OnSendNodeDataToSlave_ПриОтправкеДанныхУзлаПодчиненному"},
    {u"OnReceiveDataFromMaster",
     u"OnReceiveDataFromMaster_ПриПолученииДанныхОтГлавного"},
    {u"OnReceiveDataFromSlave",
     u"OnReceiveDataFromSlave_ПриПолученииДанныхОтПодчиненного"},
};

const EventOption* eventOptionByName(std::u16string_view name) {
    for (const EventOption& option : kEventOptions) {
        if (v8::base::equalsIgnoreCase(name, option.name)) {
            return &option;
        }
    }
    return nullptr;
}

const EventOption* eventOptionByInternal(std::u16string_view internal) {
    for (const EventOption& option : kEventOptions) {
        if (v8::base::equalsIgnoreCase(internal, option.internal)) {
            return &option;
        }
    }
    return nullptr;
}

std::u16string eventNameFromInternal(std::u16string_view internal) {
    const std::size_t underscore = internal.find(u'_');
    return underscore == std::u16string_view::npos
               ? std::u16string(internal)
               : std::u16string(internal.substr(0, underscore));
}

bool resolveEventName(std::u16string_view value, std::u16string* name,
                      std::u16string* internal, std::u16string* error) {
    const std::u16string target = v8::base::trim(value);
    if (target.empty()) {
        setError(error, u"Не указано событие подписки");
        return false;
    }
    if (const EventOption* option = eventOptionByName(target)) {
        *name = option->name;
        *internal = option->internal;
        return true;
    }
    // Разрешаем передать и внутреннее имя целиком: это удобно для чтения
    // существующих подписок и не мешает платформе.
    if (const EventOption* option = eventOptionByInternal(target)) {
        *name = option->name;
        *internal = option->internal;
        return true;
    }
    setError(error, u"Неизвестное событие подписки «" + target + u"»");
    return false;
}

bool objectTypeUuidOf(std::u16string_view text, std::u16string* typeUuid) {
    cf::TextNode root;
    if (!cf::parseText(text, root, nullptr) || root.children.size() < 2 ||
        !root.children[1].isList() || root.children[1].children.size() < 2) {
        return false;
    }
    const std::u16string uuid = root.children[1].children[1].scalar();
    if (uuid.empty()) {
        return false;
    }
    *typeUuid = uuid;
    return true;
}

std::u16string objectMarkerOf(std::u16string_view text) {
    cf::TextNode root;
    if (!cf::parseText(text, root, nullptr) || root.children.size() < 2 ||
        !root.children[1].isList() || root.children[1].children.empty()) {
        return {};
    }
    return root.children[1].children[0].scalar();
}

const EventObjectKind* eventObjectKindByPrefix(std::u16string_view prefix) {
    for (const EventObjectKind& kind : kEventObjectKinds) {
        if (v8::base::equalsIgnoreCase(prefix, kind.prefix)) {
            return &kind;
        }
    }
    return nullptr;
}

const EventObjectKind* eventObjectKindByMarker(std::u16string_view marker) {
    for (const EventObjectKind& kind : kEventObjectKinds) {
        if (marker == kind.marker) {
            return &kind;
        }
    }
    return nullptr;
}

const EventTypeSet* eventTypeSetByName(std::u16string_view name) {
    for (const EventTypeSet& set : kEventTypeSets) {
        if (v8::base::equalsIgnoreCase(name, set.name)) {
            return &set;
        }
    }
    return nullptr;
}

const EventTypeSet* eventTypeSetByUuid(std::u16string_view uuid) {
    for (const EventTypeSet& set : kEventTypeSets) {
        if (v8::base::equalsIgnoreCase(uuid, set.uuid)) {
            return &set;
        }
    }
    return nullptr;
}

/// Находит файл объекта любого раздела по GUID класса и имени.
bool findEventObjectFile(const std::vector<FileRow>& rows, std::u16string_view classId,
                         std::u16string_view name, const FileRow** objectRow,
                         std::u16string* objectText, DescriptorSpans* spans,
                         std::u16string* error) {
    std::u16string configText;
    const FileRow* configRow = nullptr;
    if (!loadConfigRowText(rows, &configText, &configRow, error)) {
        return false;
    }
    (void)configRow;
    std::u16string listError;
    const std::vector<std::u16string> uuids = classListUuids(configText, classId, &listError);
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
    setError(error, u"Объект «" + std::u16string(name) + u"» не найден в конфигурации");
    return false;
}

struct EventSource {
    std::u16string uuid;
    std::u16string name;
};

bool resolveEventSource(const std::vector<FileRow>& rows, std::u16string_view value,
                        EventSource* source, std::u16string* error) {
    std::u16string target = v8::base::trim(value);
    if (target.empty()) {
        setError(error, u"Не указан источник подписки");
        return false;
    }
    if (target.rfind(u"cfg:", 0) == 0) {
        target = target.substr(4);
    }
    if (target[0] == u'#') {
        source->uuid = target.substr(1);
        source->name = target;
        return !source->uuid.empty();
    }
    if (const EventTypeSet* set = eventTypeSetByName(target)) {
        source->uuid = set->uuid;
        source->name = set->name;
        return true;
    }
    const std::size_t dot = target.find(u'.');
    if (dot != std::u16string::npos) {
        const EventObjectKind* kind = eventObjectKindByPrefix(
            std::u16string_view(target).substr(0, dot));
        if (kind != nullptr) {
            const std::u16string objectName =
                v8::base::trim(std::u16string_view(target).substr(dot + 1));
            const FileRow* objectRow = nullptr;
            std::u16string objectText;
            DescriptorSpans spans;
            if (!findEventObjectFile(rows, kind->classId, objectName, &objectRow, &objectText,
                                     &spans, error)) {
                return false;
            }
            (void)objectRow;
            std::u16string typeUuid;
            if (!objectTypeUuidOf(objectText, &typeUuid)) {
                setError(error, u"Не удалось определить тип объекта «" + spans.name + u"»");
                return false;
            }
            source->uuid = typeUuid;
            source->name = std::u16string(kind->prefix) + u"." + spans.name;
            return true;
        }
    }
    setError(error, u"Источник подписки «" + target +
                        u"» не распознан: укажите Catalog.<имя>, Document.<имя> "
                        u"или набор типов (CatalogObject и т. п.)");
    return false;
}

bool resolveEventSources(const std::vector<FileRow>& rows,
                         const std::vector<std::u16string>& values,
                         std::vector<EventSource>* sources, std::u16string* error) {
    sources->clear();
    for (const std::u16string& value : values) {
        EventSource source;
        if (!resolveEventSource(rows, value, &source, error)) {
            return false;
        }
        sources->push_back(std::move(source));
    }
    if (sources->empty()) {
        setError(error, u"У подписки должен быть хотя бы один источник");
        return false;
    }
    return true;
}

/// Один проход по файлам конфигурации: uuid типа объекта → `Catalog.<Имя>`
/// или `Document.<Имя>`.  Без этого списка 305 подписок заставляли бы
/// перечитывать всю конфигурацию для каждого источника.
using EventSourceNameMap = std::map<std::u16string, std::u16string>;

void collectEventSourceNames(const std::vector<FileRow>& rows, EventSourceNameMap* names) {
    for (const FileRow& row : rows) {
        if (!isBareGuidName(row.name)) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row.stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        const EventObjectKind* kind = eventObjectKindByMarker(objectMarkerOf(*text));
        if (kind == nullptr) {
            continue;
        }
        std::u16string typeUuid;
        if (!objectTypeUuidOf(*text, &typeUuid)) {
            continue;
        }
        DescriptorSpans spans;
        if (locateDescriptor(*text, row.name, spans, nullptr)) {
            names->emplace(typeUuid, std::u16string(kind->prefix) + u"." + spans.name);
        }
    }
}

std::u16string eventSourceNameForUuid(std::u16string_view uuid,
                                      const EventSourceNameMap& names) {
    if (const EventTypeSet* set = eventTypeSetByUuid(uuid)) {
        return set->name;
    }
    const auto found = names.find(std::u16string(uuid));
    if (found != names.end()) {
        return found->second;
    }
    return u"#" + std::u16string(uuid);
}

struct ParsedEventSubscription {
    EventSubscriptionInfo info;
    std::u16string eventInternal;
    std::u16string handlerModule;
    std::u16string handlerMethod;
};

bool parseEventSubscriptionText(std::u16string_view text, ParsedEventSubscription* parsed,
                                std::u16string* error) {
    cf::TextNode root;
    if (!cf::parseText(text, root, nullptr)) {
        setError(error, u"Не удалось разобрать подписку на событие");
        return false;
    }
    if (root.children.size() < 2 || !root.children[1].isList()) {
        setError(error, u"Описатель подписки на событие имеет неверную структуру");
        return false;
    }
    const cf::TextNode& object = root.children[1];
    if (object.children.size() < 6 || !object.children[1].isList()) {
        setError(error, u"Описатель подписки на событие имеет неверную структуру");
        return false;
    }
    const cf::TextNode& descriptor = object.children[1];
    if (descriptor.children.size() < 5 || !descriptor.children[1].isList() ||
        descriptor.children[1].children.size() < 3) {
        setError(error, u"В подписке на событие нет описателя свойств");
        return false;
    }
    parsed->info.uuid = descriptor.children[1].children[2].scalar();
    parsed->info.name = descriptor.children[2].scalar();
    const cf::TextNode& synonym = descriptor.children[3];
    if (synonym.isList()) {
        for (const cf::TextNode& part : synonym.children) {
            if (part.isString() && part.value != u"ru") {
                parsed->info.synonym = part.value;
            }
        }
    }
    if (descriptor.children.size() > 4) {
        parsed->info.comment = descriptor.children[4].scalar();
    }
    parsed->eventInternal = object.children[3].scalar();
    parsed->info.event = eventNameFromInternal(parsed->eventInternal);
    parsed->handlerModule = object.children[4].scalar();
    parsed->handlerMethod = object.children[5].scalar();

    parsed->info.sources.clear();
    const cf::TextNode& pattern = object.children[2];
    for (std::size_t i = 1; i < pattern.children.size(); ++i) {
        const cf::TextNode& source = pattern.children[i];
        if (!source.isList() || source.children.size() < 2 || source.children[0].scalar() != u"#" ||
            source.children[1].scalar().empty()) {
            continue;
        }
        parsed->info.sources.push_back(u"#" + source.children[1].scalar());
    }
    return true;
}

bool findEventSubscriptionFile(const std::vector<FileRow>& rows, std::u16string_view name,
                               const FileRow** objectRow, std::u16string* objectText,
                               DescriptorSpans* spans, std::u16string* error) {
    std::u16string configText;
    const FileRow* configRow = nullptr;
    if (!loadConfigRowText(rows, &configText, &configRow, error)) {
        return false;
    }
    (void)configRow;
    std::u16string listError;
    const std::vector<std::u16string> uuids =
        classListUuids(configText, kEventSubscriptionsClass, &listError);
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
    setError(error, u"Подписка на событие «" + std::u16string(name) +
                        u"» не найдена в применённой конфигурации");
    return false;
}

bool subscriptionNameTaken(const std::vector<FileRow>& rows,
                           const std::vector<std::u16string>& uuids,
                           std::u16string_view name, std::u16string_view exceptUuid) {
    for (const std::u16string& uuid : uuids) {
        if (!exceptUuid.empty() && v8::base::equalsIgnoreCase(uuid, exceptUuid)) {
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
        DescriptorSpans spans;
        if (locateDescriptor(*text, uuid, spans, nullptr) &&
            v8::base::equalsIgnoreCase(spans.name, name)) {
            return true;
        }
    }
    return false;
}

bool resolveHandler(const std::vector<FileRow>& rows, std::u16string_view value,
                    std::u16string* moduleUuid, std::u16string* method,
                    std::u16string* canonical, std::u16string* error) {
    std::u16string target = v8::base::trim(value);
    if (target.empty()) {
        setError(error, u"Не указан обработчик подписки");
        return false;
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
    if (!strip(u"CommonModule.")) {
        (void)strip(u"ОбщийМодуль.");
    }
    const std::size_t dot = target.find(u'.');
    if (dot == std::u16string::npos) {
        setError(error, u"Обработчик должен иметь вид CommonModule.<модуль>.<метод>");
        return false;
    }
    const std::u16string moduleName = v8::base::trim(std::u16string_view(target).substr(0, dot));
    const std::u16string methodName = v8::base::trim(std::u16string_view(target).substr(dot + 1));
    if (moduleName.empty() || methodName.empty()) {
        setError(error, u"Обработчик должен иметь вид CommonModule.<модуль>.<метод>");
        return false;
    }
    const FileRow* moduleRow = findCommonModuleFile(rows, moduleName, error);
    if (moduleRow == nullptr) {
        return false;
    }
    const std::optional<std::u16string> moduleText = decodePayload(moduleRow->stored, error);
    if (!moduleText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> actualName = commonModuleName(*moduleText);
    if (!actualName.has_value()) {
        setError(error, u"Не удалось прочитать имя общего модуля «" + moduleName + u"»");
        return false;
    }
    *moduleUuid = moduleRow->name;
    *method = methodName;
    *canonical = u"CommonModule." + *actualName + u"." + methodName;
    return true;
}

std::u16string buildEventSubscriptionText(const EventSubscriptionInfo& info,
                                          const std::u16string& eventInternal,
                                          const std::u16string& moduleUuid,
                                          const std::u16string& method) {
    std::u16string text = u"{1,\r\n{1,\r\n{3,\r\n{1,0," + info.uuid + u"},";
    text += quoteString(info.name);
    text += u",\r\n";
    text += localizedList(info.synonym);
    text += u"," + quoteString(info.comment) + u",0,0,"
            u"00000000-0000-0000-0000-000000000000,0},\r\n{\"Pattern\",\r\n";
    for (std::size_t i = 0; i < info.sources.size(); ++i) {
        if (i != 0) {
            text += u",\r\n";
        }
        text += u"{\"#\"," + info.sources[i] + u"}";
    }
    text += u"\r\n}," + quoteString(eventInternal) + u"," + moduleUuid + u"," +
            quoteString(method) + u"},0}";
    return text;
}

bool touchSubscriptionVersion(VersionsFile* versions, std::u16string_view uuid,
                              std::u16string* error) {
    auto entry = std::find_if(versions->files.begin(), versions->files.end(),
                              [&](const auto& item) {
                                  return v8::base::equalsIgnoreCase(item.first, uuid);
                              });
    const std::u16string value = v8::base::Guid::generate().toString();
    if (entry != versions->files.end()) {
        entry->second = value;
    } else {
        versions->files.emplace_back(std::u16string(uuid), value);
    }
    std::sort(versions->files.begin(), versions->files.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.first < rhs.first; });
    versions->configurationVersion = v8::base::Guid::generate().toString();
    (void)error;
    return true;
}

} // namespace

bool addEventSubscription(v8::storage::DatabaseEditor& editor,
                          const EventSubscriptionDraft& draft,
                          EventSubscriptionResult* result, std::u16string* error) {
    const std::u16string name = v8::base::trim(draft.name);
    if (!isValidCatalogName(name, error)) {
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    if (!applyPendingConfigurationIfAny(editor, error)) {
        return false;
    }
    table = editor.findTable(kConfigTable);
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
        const Table* updated = editor.findTable(kConfigTable);
        if (updated == nullptr) {
            setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
            return false;
        }
        rows.clear();
        if (!readFileRows(*updated, rows, error)) {
            return false;
        }
    }
    std::u16string configText;
    const FileRow* configRow = nullptr;
    if (!loadConfigRowText(rows, &configText, &configRow, error)) {
        return false;
    }
    std::u16string listError;
    const std::vector<std::u16string> existing =
        classListUuids(configText, kEventSubscriptionsClass, &listError);
    if (!listError.empty()) {
        setError(error, listError);
        return false;
    }
    if (subscriptionNameTaken(rows, existing, name, {})) {
        setError(error, u"Подписка на событие «" + name + u"» уже есть в конфигурации");
        return false;
    }

    std::vector<EventSource> sources;
    if (!resolveEventSources(rows, draft.sources, &sources, error)) {
        return false;
    }
    std::u16string eventName;
    std::u16string eventInternal;
    if (!resolveEventName(draft.event, &eventName, &eventInternal, error)) {
        return false;
    }
    std::u16string moduleUuid;
    std::u16string method;
    std::u16string handler;
    if (!resolveHandler(rows, draft.handler, &moduleUuid, &method, &handler, error)) {
        return false;
    }

    EventSubscriptionInfo info;
    info.uuid = v8::base::Guid::generate().toString();
    info.name = name;
    info.synonym = draft.synonym;
    info.comment = draft.comment;
    info.event = eventName;
    info.handler = handler;
    for (const EventSource& source : sources) {
        info.sources.push_back(source.uuid);
    }
    const std::u16string descriptor = buildEventSubscriptionText(info, eventInternal, moduleUuid,
                                                                  method);
    const std::optional<std::u16string> updatedConfig =
        addToClassList(configText, kEventSubscriptionsClass, info.uuid, error);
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
        addVersionEntry(*versionsText, info.uuid, v8::base::Guid::generate().toString(), error);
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
    const std::vector<std::uint8_t> descriptorPayload = encodePayload(descriptor);
    if (!appendFileRow(editor, kConfigTable, info.uuid, u"0", numberText(descriptorPayload.size()),
                       u"0", v8::storage::deflateStored(descriptorPayload), error)) {
        return false;
    }
    std::size_t removedCaches = bootstrappedCaches;
    if (!resetStructuralCaches(editor, &removedCaches, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = info.uuid;
        result->name = info.name;
        result->configurationCreated = configurationCreated;
        result->cachesReset = removedCaches;
    }
    return true;
}

bool readEventSubscription(const std::filesystem::path& databasePath, std::u16string_view name,
                           EventSubscriptionInfo* info, std::u16string* error) {
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    const Table* table = database->findTable(kConfigTable);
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
    if (!findEventSubscriptionFile(rows, name, &row, &text, &spans, error)) {
        return false;
    }
    (void)row;
    ParsedEventSubscription parsed;
    if (!parseEventSubscriptionText(text, &parsed, error)) {
        return false;
    }
    info->uuid = parsed.info.uuid;
    info->name = parsed.info.name;
    info->synonym = parsed.info.synonym;
    info->comment = parsed.info.comment;
    info->event = parsed.info.event;
    info->handler = parsed.info.handler;
    EventSourceNameMap sourceNames;
    collectEventSourceNames(rows, &sourceNames);
    info->sources.clear();
    for (const std::u16string& source : parsed.info.sources) {
        info->sources.push_back(eventSourceNameForUuid(source.substr(1), sourceNames));
    }
    // Обработчик собирается из uuid общего модуля и метода; если модуль
    // переименован, показываем актуальное имя.
    const FileRow* moduleRow = findFile(rows, parsed.handlerModule);
    if (moduleRow != nullptr) {
        const std::optional<std::u16string> moduleText = decodePayload(moduleRow->stored, nullptr);
        if (moduleText.has_value()) {
            const std::optional<std::u16string> moduleName = commonModuleName(*moduleText);
            if (moduleName.has_value()) {
                info->handler = u"CommonModule." + *moduleName + u"." + parsed.handlerMethod;
            }
        }
    }
    if (info->handler.empty()) {
        info->handler = u"#" + parsed.handlerModule + u"." + parsed.handlerMethod;
    }
    return true;
}

bool listEventSubscriptions(const std::filesystem::path& databasePath,
                            std::vector<EventSubscriptionInfo>* subscriptions,
                            std::u16string* error) {
    subscriptions->clear();
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    const Table* table = database->findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    std::u16string configText;
    const FileRow* configRow = nullptr;
    if (!loadConfigRowText(rows, &configText, &configRow, error)) {
        return false;
    }
    (void)configRow;
    std::u16string listError;
    const std::vector<std::u16string> uuids =
        classListUuids(configText, kEventSubscriptionsClass, &listError);
    if (!listError.empty()) {
        setError(error, listError);
        return false;
    }
    EventSourceNameMap sourceNames;
    collectEventSourceNames(rows, &sourceNames);
    for (const std::u16string& uuid : uuids) {
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, error);
        if (!text.has_value()) {
            return false;
        }
        ParsedEventSubscription parsed;
        if (!parseEventSubscriptionText(*text, &parsed, error)) {
            return false;
        }
        EventSubscriptionInfo info;
        info.uuid = parsed.info.uuid;
        info.name = parsed.info.name;
        info.synonym = parsed.info.synonym;
        info.comment = parsed.info.comment;
        info.event = parsed.info.event;
        info.handler = parsed.info.handler;
        for (const std::u16string& source : parsed.info.sources) {
            info.sources.push_back(eventSourceNameForUuid(source.substr(1), sourceNames));
        }
        const FileRow* moduleRow = findFile(rows, parsed.handlerModule);
        if (moduleRow != nullptr) {
            const std::optional<std::u16string> moduleText =
                decodePayload(moduleRow->stored, nullptr);
            if (moduleText.has_value()) {
                const std::optional<std::u16string> moduleName = commonModuleName(*moduleText);
                if (moduleName.has_value()) {
                    info.handler = u"CommonModule." + *moduleName + u"." + parsed.handlerMethod;
                }
            }
        }
        if (info.handler.empty()) {
            info.handler = u"#" + parsed.handlerModule + u"." + parsed.handlerMethod;
        }
        subscriptions->push_back(std::move(info));
    }
    return true;
}

bool updateEventSubscription(v8::storage::DatabaseEditor& editor,
                             const EventSubscriptionUpdate& update,
                             EventSubscriptionResult* result, std::u16string* error) {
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
    std::u16string configText;
    const FileRow* configRow = nullptr;
    if (!loadConfigRowText(rows, &configText, &configRow, error)) {
        return false;
    }
    (void)configRow;
    const FileRow* row = nullptr;
    std::u16string text;
    DescriptorSpans spans;
    if (!findEventSubscriptionFile(rows, update.name, &row, &text, &spans, error)) {
        return false;
    }
    ParsedEventSubscription existing;
    if (!parseEventSubscriptionText(text, &existing, error)) {
        return false;
    }
    EventSubscriptionInfo next = existing.info;
    if (!update.newName.empty()) {
        next.name = v8::base::trim(update.newName);
        if (!isValidCatalogName(next.name, error)) {
            return false;
        }
        if (!v8::base::equalsIgnoreCase(next.name, existing.info.name)) {
            std::u16string listError;
            const std::vector<std::u16string> uuids =
                classListUuids(configText, kEventSubscriptionsClass, &listError);
            if (!listError.empty()) {
                setError(error, listError);
                return false;
            }
            if (subscriptionNameTaken(rows, uuids, next.name, existing.info.uuid)) {
                setError(error, u"Подписка на событие «" + next.name + u"» уже есть в конфигурации");
                return false;
            }
        }
    }
    if (update.updateSynonym) {
        next.synonym = update.synonym;
    }
    if (update.updateComment) {
        next.comment = update.comment;
    }
    std::u16string eventInternal = existing.eventInternal;
    if (update.updateEvent) {
        std::u16string eventName;
        if (!resolveEventName(update.event, &eventName, &eventInternal, error)) {
            return false;
        }
        next.event = eventName;
    }
    std::u16string moduleUuid = existing.handlerModule;
    std::u16string method = existing.handlerMethod;
    if (update.updateHandler) {
        if (!resolveHandler(rows, update.handler, &moduleUuid, &method, &next.handler, error)) {
            return false;
        }
    }
    if (update.updateSources) {
        std::vector<EventSource> sources;
        if (!resolveEventSources(rows, update.sources, &sources, error)) {
            return false;
        }
        next.sources.clear();
        for (const EventSource& source : sources) {
            next.sources.push_back(source.uuid);
        }
    }
    next.uuid = existing.info.uuid;
    const std::u16string descriptor =
        buildEventSubscriptionText(next, eventInternal, moduleUuid, method);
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
    if (!touchSubscriptionVersion(&versions, next.uuid, error)) {
        return false;
    }
    const std::u16string updatedVersions = writeVersions(versions);
    const std::vector<std::uint8_t> descriptorPayload = encodePayload(descriptor);
    if (!replaceFileRow(editor, kConfigTable, *row,
                        v8::storage::deflateStored(descriptorPayload), descriptorPayload.size(),
                        error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(),
                        error)) {
        return false;
    }
    std::size_t removedCaches = 0;
    if (!resetStructuralCaches(editor, &removedCaches, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = next.uuid;
        result->name = next.name;
        result->cachesReset = removedCaches;
    }
    return true;
}

bool removeEventSubscription(v8::storage::DatabaseEditor& editor, std::u16string_view name,
                             std::u16string* error) {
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
    std::u16string configText;
    const FileRow* configRow = nullptr;
    if (!loadConfigRowText(rows, &configText, &configRow, error)) {
        return false;
    }
    (void)configRow;
    const FileRow* row = nullptr;
    std::u16string text;
    DescriptorSpans spans;
    if (!findEventSubscriptionFile(rows, name, &row, &text, &spans, error)) {
        return false;
    }
    ParsedEventSubscription parsed;
    if (!parseEventSubscriptionText(text, &parsed, error)) {
        return false;
    }
    const std::u16string uuid = parsed.info.uuid;
    if (!editor.deleteRecord(kConfigTable, row->record, error)) {
        return false;
    }
    const std::optional<std::u16string> updatedConfig =
        removeFromClassList(configText, kEventSubscriptionsClass, uuid, error);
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
    versions.files.erase(std::remove_if(versions.files.begin(), versions.files.end(),
                                        [&](const auto& item) {
                                            return v8::base::equalsIgnoreCase(item.first, uuid);
                                        }),
                         versions.files.end());
    versions.configurationVersion = v8::base::Guid::generate().toString();
    const std::u16string updatedVersions = writeVersions(versions);
    const std::vector<std::uint8_t> configPayload = encodePayload(*updatedConfig);
    if (!replaceFileRow(editor, kConfigTable, *configRow,
                        v8::storage::deflateStored(configPayload), configPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(),
                        error)) {
        return false;
    }
    std::size_t removedCaches = 0;
    if (!resetStructuralCaches(editor, &removedCaches, error)) {
        return false;
    }
    return true;
}
