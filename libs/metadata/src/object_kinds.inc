namespace detail {

/// Значение свойства вида: имя платформы, число в описателе и подпись диалога.
struct ObjectKindPropertyValueEntry {
    const char16_t* name;
    const char16_t* number;
    const char16_t* title;
};

/// Свойство описателя, которое умеет править движок.  `defaultValue` — значение,
/// с которым вид создаётся; пустой список `values` — свободное значение (не у
/// группы команд: у неё все свойства именованные).
struct ObjectKindPropertyEntry {
    const char16_t* key;
    const char16_t* title;
    const char16_t* defaultValue;
    std::span<const ObjectKindPropertyValueEntry> values;
    /// Что хранит свойство: именованное значение, свободный текст, путь ссылки
    /// или список путей (ADR-0105).
    ObjectPropertyKind kind;
    /// Платформа не грузит объект без этого свойства.
    bool required;
    /// `ID;ID` — виды, которые вправе назвать путь ссылки; пусто — любой вид
    /// из `kReferenceKindEntries`.
    const char16_t* referenceKinds;
    /// Для списка ссылок: текст одного элемента, `@REF@` — UUID объекта.
    const char16_t* itemTemplate;
    /// Значение, которое движок подставляет, когда свойство не задано, а
    /// `defaultValue` пуст: шаблон заполнителей вида (`@RAWNAME@.1cws`).
    /// Так «файл публикации» web-сервиса получает имя объекта, хотя в диалоге
    /// поле остаётся пустым и заполняется по желанию (ADR-0110).
    const char16_t* autoValue;
};

/// Payload-файл вида рядом с описателем (`<uuid>.<суффикс>`, ADR-0108).
/// `defaultBytes` — тело, которое движок пишет при создании объекта; пустой
/// массив — payload создаётся отдельной командой (модуль команды).
struct ObjectKindPayloadEntry {
    const char16_t* suffix;
    const char16_t* title;
    ObjectPayloadKind kind;
    const std::uint8_t* defaultBytes;
    std::size_t defaultSize;
    /// Свойство описателя, которое выбирает раскладку payload (ADR-0109): при
    /// значении `base64Value` тело хранится в base64-обёртке `kind`, при любом
    /// другом — сырыми байтами.  Пусто — раскладка одна для всего вида.  Так у
    /// общего макета тип `BinaryData` (число `1`) оборачивается в base64, а
    /// табличный документ, текстовый документ и схема компоновки лежат байтами.
    const char16_t* switchProperty;
    const char16_t* base64Value;
};

/// Внутренняя запись реестра видов: публичные поля плюс шаблон описателя и
/// значения заполнителей по умолчанию.  Шаблон снят с платформы 8.3.27
/// (ADR-0104): UUID объекта, имя, синоним и комментарий подставляются при
/// создании, свойства — из `properties`.
struct ObjectKindEntry {
    const char16_t* id;
    const char16_t* title;
    const char16_t* pluralTitle;
    const char16_t* addActionTitle;
    const char16_t* editActionTitle;
    const char16_t* removeActionTitle;
    const char16_t* collectionUuid;
    ObjectKindStorage storage;
    bool createsTables;
    const char16_t* templateText;
    /// `KEY=VALUE;KEY=VALUE` — значения заполнителей, которые не являются
    /// настраиваемыми свойствами (например, служебные поля описателя).
    const char16_t* defaults;
    /// `KEY;KEY` — заполнители, значение которых платформа генерирует при
    /// создании объекта: внутренние идентификаторы вида (TypeId/ValueId
    /// порождённых типов).  При каждом создании подставляется новый UUID.
    const char16_t* generated;
    /// Заполнители шаблона, которые показываются в диалоге и правятся
    /// именованными значениями.
    std::span<const ObjectKindPropertyEntry> properties;
    /// Файлы payload рядом с описателем; пусто — вид пишет только описатель.
    std::span<const ObjectKindPayloadEntry> payloads;
    /// Коллекция именованных значений внутри описателя — значения перечисления
    /// (`bee0a08c-…`, ADR-0112); пусто — такой коллекции у вида нет.
    const char16_t* valuesCollectionUuid = nullptr;
};

} // namespace detail

/// Вид, на который может указывать путь ссылки: английское имя в пути
/// (`Catalog.Организации`) и GUID коллекции в корне конфигурации (ADR-0105).
/// Русское название вида (`Справочник`) путь тоже принимает — его берут из
/// таблицы коллекций читателя конфигурации.
struct ReferenceKindEntry {
    const char16_t* id;
    const char16_t* collectionUuid;
};

/// Порядок — порядок коллекций в корне конфигурации.
constexpr ReferenceKindEntry kReferenceKindEntries[] = {
    {u"Constant", u"0195e80c-b157-11d4-9435-004095e12fc7"},
    {u"Catalog", u"cf4abea6-37b2-11d4-940f-008048da11f9"},
    {u"Document", u"061d872a-5787-460e-95ac-ed74ea3a3e84"},
    {u"DocumentJournal", u"4612bd75-71b7-4a5c-8cc5-2b0b65f9fa0d"},
    {u"Enum", u"f6a80749-5ad7-400b-8519-39dc5dff2542"},
    {u"Report", u"631b75a0-29e2-11d6-a3c7-0050bae0a776"},
    {u"DataProcessor", u"bf845118-327b-4682-b5c6-285d2a0eb296"},
    {u"ExchangePlan", u"857c4a91-e5f4-4fac-86ec-787626f1c108"},
    {u"ChartOfAccounts", u"238e7e88-3c5f-48b2-8a3b-81ebbecb20ed"},
    {u"ChartOfCharacteristicTypes", u"82a1b659-b220-4d94-a9bd-14d757b95a48"},
    {u"ChartOfCalculationTypes", u"30b100d6-b29f-47ac-aec7-cb8ca8a54767"},
    {u"InformationRegister", u"13134201-f60b-11d5-a3c7-0050bae0a776"},
    {u"AccumulationRegister", u"b64d9a40-1642-11d6-a3c7-0050bae0a776"},
    {u"AccountingRegister", u"2deed9b8-0056-4ffe-a473-c20a6c32a0bc"},
    {u"CalculationRegister", u"f2de87a8-64e5-45eb-a22d-b3aedab050e7"},
    {u"Sequence", u"bc587f20-35d9-11d6-a3c7-0050bae0a776"},
    {u"BusinessProcess", u"fcd3404e-1523-48ce-9bc0-ecdb822684a1"},
    {u"Task", u"3e63355c-1378-4953-be9b-1deb5fb6bec5"},
    {u"ExternalDataSource", u"5274d9fc-9c3a-4a71-8f5e-a0db8ab23de5"},
    {u"CommonModule", u"0fe48980-252d-11d6-a3c7-0050bae0a776"},
    {u"CommonForm", u"07ee8426-87f1-11d5-b99c-0050bae0a95d"},
    {u"CommonTemplate", u"0c89c792-16c3-11d5-b96b-0050bae0a95d"},
    {u"CommonPicture", u"7dcd43d9-aca5-4926-b549-1842e6a4e8cf"},
    {u"CommonCommand", u"2f1a5187-fb0e-4b05-9489-dc5dd6412348"},
    {u"CommandGroup", u"1c57eabe-7349-44b3-b1de-ebfeab67b47d"},
    {u"CommonAttribute", u"15794563-ccec-41f6-a83c-ec5f7b9a5bc1"},
    {u"Role", u"09736b02-9cac-4e3f-b4f7-d3e9576ab948"},
    {u"Subsystem", u"37f2fa9a-b276-11d4-9435-004095e12fc7"},
    {u"SessionParameter", u"24c43748-c938-45d0-8d14-01424a72b11e"},
    {u"FunctionalOption", u"af547940-3268-434f-a3e7-e47d6d2638c3"},
    {u"FunctionalOptionsParameter", u"30d554db-541e-4f62-8970-a1c6dcfeb2bc"},
    {u"DefinedType", u"c045099e-13b9-4fb6-9d50-fca00202971e"},
    {u"FilterCriterion", u"3e7bfcc0-067d-11d6-a3c7-0050bae0a776"},
    {u"EventSubscription", u"4e828da6-0f44-4b5b-b1c0-a2b3cfe7bdcc"},
    {u"ScheduledJob", u"11bdaf85-d5ad-4d91-bb24-aa0eee139052"},
    {u"SettingsStorage", u"46b4cd97-fd13-4eaa-aba2-3bddd7699218"},
    {u"Style", u"3e5404af-6ef8-4c73-ad11-91bd2dfac4c8"},
    {u"StyleItem", u"58848766-36ea-4076-8800-e91eb49590d7"},
    {u"Language", u"9cd510ce-abfc-11d4-9434-004095e12fc7"},
    {u"HTTPService", u"0fffc09c-8f4c-47cc-b41c-8d5c5a221d79"},
    {u"WebService", u"8657032e-7740-4e1d-a3ba-5dd6e8afb78f"},
    {u"XDTOPackage", u"cc9df798-7c94-4616-97d2-7aa0b7bc515e"},
    {u"IntegrationService", u"bf3420b0-f6f9-41a0-b83a-fe9d4ab0b65d"},
    {u"Bot", u"6e6dc072-b7ac-41e7-8f88-278d25b6da2a"},
    {u"WebSocketClient", u"a7641777-7813-45c6-96ef-9d51587a6ac6"},
    {u"WSReference", u"d26096fb-7a5d-4df9-af63-47d04771fa9b"},
};

/// Где в заголовке описателя вида лежит TypeId его ссылочного типа (ADR-0106).
///
/// Заголовок — `{<служебное число>,<UUID>,…}`; UUID идут парами
/// `TypeId`/`ValueId`.  У справочника, документа, плана обмена и плана видов
/// характеристик пары идут в порядке «объект», «ссылка», «выборка», «список»,
/// поэтому TypeId ссылки — третье значение; у перечисления и определяемого типа
/// первым идёт TypeId ссылки.  Видов, которых здесь нет, движок типом
/// определяемого типа не принимает: у регистров, констант и отчётов
/// ссылочного типа нет, а у планов счетов и видов расчёта, бизнес-процессов и
/// задач раскладка заголовка ещё не измерена.
struct ReferenceTypeIdPositionEntry {
    const char16_t* kindId;
    /// Сколько UUID пропустить после служебного числа.
    std::size_t uuidsBefore;
};

constexpr ReferenceTypeIdPositionEntry kReferenceTypeIdPositions[] = {
    {u"Catalog", 2},
    {u"Document", 2},
    {u"ExchangePlan", 2},
    {u"ChartOfAccounts", 2},
    {u"ChartOfCharacteristicTypes", 2},
    {u"Enum", 0},
    {u"DefinedType", 0},
};

#include "kinds/common_command.inc"
#include "kinds/common_form.inc"
#include "kinds/common_picture.inc"
#include "kinds/common_template.inc"
#include "kinds/command_group.inc"
#include "kinds/settings_storage.inc"
#include "kinds/functional_option_parameter.inc"
#include "kinds/functional_option.inc"
#include "kinds/defined_type.inc"
#include "kinds/xdto_package.inc"
#include "kinds/web_service.inc"
#include "kinds/http_service.inc"
#include "kinds/ws_reference.inc"
#include "kinds/websocket_client.inc"
#include "kinds/integration_service.inc"
#include "kinds/style.inc"
#include "kinds/enum.inc"
#include "kinds/document.inc"
#include "kinds/document_journal.inc"
#include "kinds/information_register.inc"
#include "kinds/accumulation_register.inc"
#include "kinds/chart_of_accounts.inc"
#include "kinds/chart_of_characteristic_types.inc"
#include "kinds/accounting_register.inc"

/// Виды, которые умеет писать общий движок.  Порядок — порядок коллекций в
/// корне конфигурации.
constexpr const detail::ObjectKindEntry* kObjectKindEntries[] = {
    &kDocumentKind,
    &kDocumentJournalKind,
    &kInformationRegisterKind,
    &kAccumulationRegisterKind,
    &kChartOfAccountsKind,
    &kChartOfCharacteristicTypesKind,
    &kAccountingRegisterKind,
    &kCommonFormKind,
    &kCommonTemplateKind,
    &kCommonPictureKind,
    &kCommonCommandKind,
    &kCommandGroupKind,
    &kSettingsStorageKind,
    &kFunctionalOptionsParameterKind,
    &kFunctionalOptionKind,
    &kDefinedTypeKind,
    &kXdtoPackageKind,
    &kWebServiceKind,
    &kHttpServiceKind,
    &kWsReferenceKind,
    &kWebSocketClientKind,
    &kIntegrationServiceKind,
    &kStyleKind,
    &kEnumKind,
};
