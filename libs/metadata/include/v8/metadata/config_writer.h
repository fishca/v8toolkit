#pragma once

#include <cstdint>
#include <optional>
#include <vector>
#include <string>
#include <string_view>

#include <filesystem>

#include "v8/storage/database_writer.h"
#include "v8/metadata/cf_configuration.h"
#include "v8/metadata/form_events.h"

namespace v8::metadata {

/// Checks a catalog name against the naming rules both writers enforce: letters,
/// digits and `_`, the first character is not a digit, at most 80 characters.
/// Leading and trailing spaces are ignored, as the writers trim the name.  On
/// failure `error` gets the same message the writers report.
bool isValidCatalogName(std::u16string_view name, std::u16string* error = nullptr);

/// Metadata-only description of a new catalog.
struct CatalogDraft {
    /// Name of the object, e.g. `Справочник1`.
    std::u16string name;
    /// Object UUID in canonical text form; a fresh one is generated when
    /// empty.
    std::u16string uuid;
};

struct CatalogWriteResult {
    /// UUID the object was written with (also the name of its `CONFIG` file).
    std::u16string uuid;
    /// Physical table created for the catalog, e.g. `_Reference83`; empty for
    /// the staged path, which leaves the table to the platform.
    std::u16string tableName;
    /// Number of the physical table in `DBNames`; zero for the staged path.
    std::uint32_t tableNumber = 0;
    /// Rows of derived metadata caches (`PARAMS`) dropped by the apply, so the
    /// platform rebuilds them in full on its next structure change.
    std::size_t cachesReset = 0;
    /// True when the call had to create the first configuration of an empty
    /// infobase (ADR-0033); the write then touched `CONFIG` as well.
    bool configurationCreated = false;
};

/// Metadata-only description of the first configuration of an empty infobase.
struct ConfigurationDraft {
    /// Name of the configuration; empty means `Конфигурация`.
    std::u16string name;
    /// UUID of the root object (also the name of its `CONFIG` file); a fresh
    /// one is generated when empty.
    std::u16string uuid;
    /// Default language: its name and code; empty means `Русский` and `ru`.
    std::u16string languageName;
    std::u16string languageCode;
    /// UUID of the language object; a fresh one is generated when empty.
    std::u16string languageUuid;
};

struct ConfigurationWriteResult {
    /// Name the configuration was written with (`Конфигурация` by default).
    std::u16string name;
    /// UUID of the root object — the name of the configuration file.
    std::u16string uuid;
    /// UUID of the default language object.
    std::u16string languageUuid;
    /// Rows of derived metadata caches (`PARAMS`) dropped by the write.
    std::size_t cachesReset = 0;
};

/// Changes to apply to one existing catalog (ADR-0038).  Empty optionals mean
/// "leave as is"; an empty string clears the property.
struct CatalogUpdate {
    /// Current name of the catalog, e.g. `Справочник1`.
    std::u16string object;
    /// New name; must be a valid and free catalog name.
    std::optional<std::u16string> name;
    /// Synonym in the default language (`ru`); empty clears it.
    std::optional<std::u16string> synonym;
    /// Comment; empty clears it.
    std::optional<std::u16string> comment;
    /// Свойства со страницы «Основные» палитры (ADR-0039); пустая строка
    /// очищает значение.
    std::optional<std::u16string> objectPresentation;
    std::optional<std::u16string> extendedObjectPresentation;
    std::optional<std::u16string> listPresentation;
    std::optional<std::u16string> extendedListPresentation;
    std::optional<std::u16string> explanation;
};

struct CatalogUpdateResult {
    /// UUID of the object — the name of its `CONFIG` file.
    std::u16string uuid;
    std::u16string oldName;
    /// State after the write.
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::u16string objectPresentation;
    std::u16string extendedObjectPresentation;
    std::u16string listPresentation;
    std::u16string extendedListPresentation;
    std::u16string explanation;
    /// Rows of derived metadata caches (`PARAMS`) dropped by the write.
    std::size_t cachesReset = 0;
};

/// Читает текущие свойства справочника из применённой конфигурации: имя,
/// синоним, комментарий, представления и пояснение (ADR-0038, ADR-0039).
/// Нужен интерфейсу, чтобы показать в диалоге то, что записано в базе; файл
/// открывается только на чтение.
bool readCatalogProperties(const std::filesystem::path& databasePath, std::u16string_view name,
                           CatalogUpdateResult* result, std::u16string* error);

/// Renames a catalog and changes its synonym and comment in the applied
/// configuration of a file infobase (ADR-0038).
///
/// Only the object's own text in `CONFIG` changes: the name, the synonym list
/// and the comment string of the descriptor; `versions` gets a new version for
/// that file.  The physical table, `DBSCHEMA` and `DBNames` are keyed by UUID
/// and table number, so a rename leaves the database structure alone.  Module
/// texts (`<uuid>.0`, `<uuid>.3`) are not touched: what they contain is user
/// source, even when the first line mentions the old name.
///
/// A staged configuration (`CONFIGSAVE`) must be applied or dropped first: the
/// applied `CONFIG` is the source of the change.
bool updateCatalog(v8::storage::DatabaseEditor& editor, const CatalogUpdate& update,
                   CatalogUpdateResult* result, std::u16string* error);

/// Модуль справочника, который конфигуратор показывает отдельной вкладкой.
enum class CatalogModuleKind {
    Object,  ///< «Модуль объекта», элемент `<uuid>.0`
    Manager, ///< «Модуль менеджера», элемент `<uuid>.3`
};

/// Заголовок вкладки: «Модуль объекта» или «Модуль менеджера».
std::u16string_view catalogModuleTitle(CatalogModuleKind kind);

/// Суффикс элемента в `CONFIG` (`.0` или `.3`).
std::u16string_view catalogModuleSuffix(CatalogModuleKind kind);

struct ModuleUpdateResult {
    /// Имя элемента в `CONFIG`, например `94f4f553-…-cba25aee4c44.0`.
    std::u16string elementName;
    /// Текст модуля после записи.
    std::u16string text;
    /// Элемента не было и он создан: так же поступает платформа, когда
    /// пустой модуль впервые сохраняют.
    bool created = false;
    /// Строк кэшей (`PARAMS`), сброшенных записью.
    std::size_t cachesReset = 0;
};

/// Читает текст модуля справочника из применённой конфигурации (ADR-0040).
/// `present == false` — элемента в `CONFIG` нет; 1С показывает такой модуль
/// пустым, и это нормальное состояние только что созданного справочника.
bool readCatalogModule(const std::filesystem::path& databasePath, std::u16string_view catalog,
                       CatalogModuleKind kind, std::u16string* text, bool* present,
                       std::u16string* error);

/// Тип реквизита справочника.  Пока только скалярные типы, которые проект
/// умеет и читать, и создавать (ADR-0041).
enum class AttributeKind {
    String,    ///< Строка(N)
    Number,    ///< Число(D,F)
    Date,      ///< Дата
    Boolean,   ///< Булево
    Reference, ///< СправочникСсылка.<Имя> (ADR-0045)
};

/// Зарезервированные имена реквизитов справочника: платформа не даёт
/// переопределить стандартные поля (`Ссылка`, `Код`, `Наименование`, …).
bool isReservedCatalogAttributeName(std::u16string_view name);
/// То же для реквизита табличной части (`Ссылка`, `НомерСтроки`, …).
bool isReservedTabularAttributeName(std::u16string_view name);

/// Тип реквизита словами, как в палитре 1С: «Строка(20)», «Число(10,2)».
std::u16string attributeTypeText(AttributeKind kind, std::uint32_t length,
                                 std::uint32_t digits, std::uint32_t fraction);

struct CatalogAttributeDraft {
    /// Справочник, которому добавляется реквизит.
    std::u16string catalog;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    AttributeKind kind = AttributeKind::String;
    std::uint32_t length = 20;
    std::uint32_t digits = 10;
    std::uint32_t fraction = 2;
    /// Для `Reference`: имя справочника-цели.
    std::u16string referenceName;
    /// Для составной ссылки: имена всех справочников-целей.
    std::vector<std::u16string> referenceNames;
};

struct CatalogAttributeUpdate {
    std::u16string catalog;
    /// Текущее имя реквизита.
    std::u16string name;
    std::optional<std::u16string> newName;
    std::optional<std::u16string> synonym;
    std::optional<std::u16string> comment;
    std::optional<AttributeKind> kind;
    std::optional<std::uint32_t> length;
    std::optional<std::uint32_t> digits;
    std::optional<std::uint32_t> fraction;
    /// Для `Reference`: имя справочника-цели.
    std::optional<std::u16string> referenceName;
};

struct AttributeResult {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    AttributeKind kind = AttributeKind::String;
    std::uint32_t length = 0;
    std::uint32_t digits = 0;
    std::uint32_t fraction = 0;
    std::u16string typeText;  ///< «Строка(20)», «СправочникСсылка.Типы»
    /// Для `Reference`: uuid объекта-цели и uuid типа (`CatalogRef`) из
    /// заголовка его текста — второй идёт в `{"#",uuid}`.
    std::u16string referenceUuid;
    std::u16string referenceTypeUuid;
    /// Имя таблицы-цели в `DBSCHEMA` (`Reference53`); заполняется при
    /// применении по `DBNames`.
    std::u16string referenceTable;
    /// Для ссылки: все типы-цели (`{"#",uuid}` шаблона).  У одиночной ссылки
    /// ровно один элемент; больше одного — составной тип.
    std::vector<std::u16string> referenceTypeUuids;
    /// Для ссылки: имена целей в порядке типов — для вывода.
    std::vector<std::u16string> referenceNames;
};

/// Поле регистра сведений: измерение или ресурс (коллекции `13134203` и
/// `13134202` описателя).  Реквизит регистра (`13134205`) пока не пишется.
enum class InformationRegisterFieldKind {
    Dimension,
    Resource,
};

struct InformationRegisterFieldDraft {
    InformationRegisterFieldKind kind = InformationRegisterFieldKind::Dimension;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    /// Идентификатор поля; пустой — движок генерирует и записывает его в
    /// описатель и в `DBNames` одним и тем же.
    std::u16string uuid;
    AttributeKind attributeKind = AttributeKind::String;
    std::uint32_t length = 20;
    std::uint32_t digits = 10;
    std::uint32_t fraction = 2;
    /// Для `Reference`: путь цели `Catalog.<имя>` или `Document.<имя>`.
    std::u16string referenceName;
    /// Заполняются движком при создании: UUID объекта-цели, UUID типа ссылки
    /// из заголовка его описателя и имя таблицы-цели в `DBSCHEMA`
    /// (`Reference57`, `Document75`).
    std::u16string referenceUuid;
    std::u16string referenceTypeUuid;
    std::u16string referenceTable;
};

struct InformationRegisterFieldInfo {
    std::u16string uuid;
    InformationRegisterFieldKind kind = InformationRegisterFieldKind::Dimension;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    AttributeKind attributeKind = AttributeKind::String;
    std::uint32_t length = 0;
    std::uint32_t digits = 0;
    std::uint32_t fraction = 0;
    std::u16string typeText;
    /// Для ссылки: UUID типа и имя цели (для диалога правки).
    std::u16string referenceTypeUuid;
    std::u16string referenceName;
};

/// Создаёт физическую таблицу `_InfoRg<номер>` с полями измерений и ресурсов
/// и записями `DBSCHEMA`/`DBNames` (ADR-0118).  Номера полей берутся из
/// счётчика `Fld` таблицы `DBNames`; аддитивные изменения состава полей после
/// создания пока выполняются платформой.
bool createInformationRegisterTable(v8::storage::DatabaseEditor& editor,
                                    const std::u16string& objectUuid,
                                    const std::vector<InformationRegisterFieldDraft>& fields,
                                    bool periodic, std::uint32_t* tableNumber,
                                    std::u16string* error);

/// Читает измерения и ресурсы из описателя регистра.
bool parseInformationRegisterFields(std::u16string_view descriptorText,
                                    std::vector<InformationRegisterFieldInfo>* fields,
                                    std::u16string* error);

/// Вид регистра накопления (свойство `REGISTERTYPE` описателя): остатки или
/// обороты.  У остатков есть `_RECORDKIND` и таблица итогов `_AccumRgT`, у
/// оборотов — `_AccumRgTn` (ADR-0119).
enum class AccumulationRegisterKind {
    Balance,
    Turnovers,
};

/// Поле регистра накопления: измерение или ресурс (коллекции `b64d9a43` и
/// `b64d9a41` описателя).  Структура поля и черновика та же, что у регистра
/// сведений; реквизиты регистра (`b64d9a42`) пока не пишутся.
using AccumulationRegisterFieldKind = InformationRegisterFieldKind;
using AccumulationRegisterFieldDraft = InformationRegisterFieldDraft;
using AccumulationRegisterFieldInfo = InformationRegisterFieldInfo;

/// Заменяет заготовки коллекций измерениями и ресурсами в описателе.
bool replaceAccumulationRegisterFields(
    std::u16string* descriptorText,
    const std::vector<AccumulationRegisterFieldDraft>& fields, std::u16string* error);

/// Читает измерения и ресурсы из описателя регистра накопления.
bool parseAccumulationRegisterFields(std::u16string_view descriptorText,
                                     std::vector<AccumulationRegisterFieldInfo>* fields,
                                     std::u16string* error);

/// Создаёт `_AccumRg<номер>` и таблицу итогов (`_AccumRgT`/`_AccumRgTn`) с
/// полями, индексами, записями `DBSCHEMA` и `DBNames` (ADR-0119).  Номер
/// таблицы движений — следующий после внешнего счётчика `DBNames`; номера
/// полей и таблицы итогов идут подряд за ним.  `recorderUuid` — документ-
/// регистратор: платформа не принимает регистр без регистратора, поэтому
/// таблица движений типизирована его таблицей (`Document<номер>`) и не имеет
/// `_RECORDERTREF`.
bool createAccumulationRegisterTables(
    v8::storage::DatabaseEditor& editor, const std::u16string& objectUuid,
    const std::vector<AccumulationRegisterFieldDraft>& fields, AccumulationRegisterKind kind,
    const std::u16string& recorderUuid, std::uint32_t* tableNumber, std::u16string* error);

/// Добавляет ссылку `AccumulationRegister.<имя>` в список `RegisterRecords`
/// документа-регистратора: список — 25-й элемент заголовка описателя.
bool appendAccumulationRegisterRecorder(std::u16string_view documentText,
                                        const std::u16string& registerUuid,
                                        std::u16string* updatedText, std::u16string* error);

/// Убирает ссылку на регистр из списка `RegisterRecords` документа; `changed`
/// — была ли ссылка.
bool removeAccumulationRegisterRecorder(std::u16string_view documentText,
                                        const std::u16string& registerUuid,
                                        std::u16string* updatedText, bool* changed,
                                        std::u16string* error);

/// Вид регистра по тексту описателя (нужен, чтобы выбрать шаблон при правке
/// свойств: блок стандартных реквизитов у остатков и оборотов разный).
bool accumulationRegisterKindFromText(std::u16string_view descriptorText,
                                      AccumulationRegisterKind* kind);

/// Поле регистра бухгалтерии: измерение или ресурс (коллекции `35b63b9d` и
/// `63405499` описателя).  Структура поля и черновика та же, что у регистра
/// сведений; реквизиты, субконто и предопределённые счета пока не пишутся.
using AccountingRegisterFieldKind = InformationRegisterFieldKind;
using AccountingRegisterFieldDraft = InformationRegisterFieldDraft;
using AccountingRegisterFieldInfo = InformationRegisterFieldInfo;

/// Настройки регистра бухгалтерии из заголовка описателя (ADR-0121).
struct AccountingRegisterSettings {
    /// `Correspondence`: пара счетов дебета и кредита вместо одного счёта.
    bool correspondence = false;
    /// `EnableTotalsSplitting`: разделитель итогов `_SPLITTER`.
    bool totalsSplitting = false;
    /// `FullTextSearch` (`Use` по умолчанию).
    bool fullTextSearch = true;
    /// `DataLockControlMode`: `Managed` (1) или `Automatic` (0).
    bool managedLocks = false;
    /// `PeriodAdjustmentLength`; при нуле поля `_PERIODADJUSTMENT` нет, а
    /// заголовок описателя на один элемент короче.
    std::uint32_t periodAdjustmentLength = 1;
    /// UUID плана счетов из заголовка (`19`-й элемент).
    std::u16string chartUuid;
};

/// Заменяет пустые коллекции измерениями и ресурсами в описателе.
bool replaceAccountingRegisterFields(
    std::u16string* descriptorText,
    const std::vector<AccountingRegisterFieldDraft>& fields, std::u16string* error);

/// Читает измерения и ресурсы из описателя регистра бухгалтерии.
bool parseAccountingRegisterFields(std::u16string_view descriptorText,
                                   std::vector<AccountingRegisterFieldInfo>* fields,
                                   std::u16string* error);

/// Читает настройки из заголовка описателя (корреспонденция, блокировка,
/// полнотекстовый поиск, разделитель итогов, длина корректировки периода и
/// план счетов).
bool parseAccountingRegisterSettings(std::u16string_view descriptorText,
                                     AccountingRegisterSettings* settings,
                                     std::u16string* error);

/// Создаёт таблицы регистра: `_AccRg<номер>`, `_AccRgAT0<номер>`, при
/// корреспонденции ещё `_AccRgCT<номер>`, и `_AccRgOpt<номер>`, вместе с
/// `DBSCHEMA` и `DBNames` (ADR-0121).  Номера таблиц, полей, индексов
/// измерений и оборотов идут подряд, как у платформы.
bool createAccountingRegisterTables(
    v8::storage::DatabaseEditor& editor, const std::u16string& objectUuid,
    const std::vector<AccountingRegisterFieldDraft>& fields,
    const AccountingRegisterSettings& settings, const std::u16string& chartUuid,
    const std::u16string& recorderUuid, std::uint32_t* tableNumber, std::u16string* error);

/// Реквизиты справочника из текущей конфигурации (применённой или
/// неприменённой — как их видит конфигуратор, ADR-0030).
bool readCatalogAttributes(const std::filesystem::path& databasePath, std::u16string_view catalog,
                           std::vector<AttributeResult>* attributes, std::u16string* error);

/// Табличная часть справочника: метаданные плюс физическая таблица, которую
/// ей назначила база (`DBNames`: `{uuid,"VT",N}`).
struct TabularSectionResult {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::uint32_t tableNumber = 0;
    std::u16string tableName;  ///< «_Reference53_VT103»
    std::vector<AttributeResult> attributes;
};

/// Разбор табличных частей по готовым текстам: `catalogText` — текст
/// справочника из `CONFIG`/`CONFIGSAVE`, `catalogUuid` — его uuid,
/// `dbNamesText` — текст `DBNames`.  Выделено из чтения базы для тестов.
bool parseTabularSectionsText(std::u16string_view catalogText, std::u16string_view catalogUuid,
                             std::u16string_view dbNamesText,
                             std::vector<TabularSectionResult>* sections,
                             std::u16string* error);

/// Заготовка новой табличной части. Реквизиты — те же `CatalogAttributeDraft`,
/// что и у справочника (поле `catalog` не используется).
struct TabularSectionDraft {
    std::u16string catalog;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::vector<CatalogAttributeDraft> attributes;
};

/// Добавляет табличную часть в неприменённую конфигурацию (`CONFIGSAVE`).
/// Физическую таблицу, `DBSCHEMA`/`SCHEMASTORAGE` и `DBNames` создаёт
/// применение конфигурации (своё — ADR-0044, иначе платформа).
bool addTabularSection(v8::storage::DatabaseEditor& editor, const TabularSectionDraft& draft,
                       TabularSectionResult* result, std::u16string* error);

/// Удаляет табличную часть из неприменённой конфигурации.  Физическую
/// таблицу платформа не удаляет (замер ADR-0044): остаются `VT`/`LineNo` в
/// `DBNames` и запись в `DBSCHEMA`, поэтому своё применение ничего не дропает.
bool removeTabularSection(v8::storage::DatabaseEditor& editor, std::u16string_view catalog,
                          std::u16string_view section, std::u16string* error);

/// Добавляет, меняет и удаляет реквизит табличной части в неприменённой
/// конфигурации.  Физические поля перестраивает применение (ADR-0044).
bool addTabularSectionAttribute(v8::storage::DatabaseEditor& editor,
                                std::u16string_view catalog, std::u16string_view section,
                                const CatalogAttributeDraft& draft, AttributeResult* result,
                                std::u16string* error);
bool updateTabularSectionAttribute(v8::storage::DatabaseEditor& editor,
                                   std::u16string_view catalog, std::u16string_view section,
                                   const CatalogAttributeUpdate& update,
                                   AttributeResult* result, std::u16string* error);
bool removeTabularSectionAttribute(v8::storage::DatabaseEditor& editor,
                                   std::u16string_view catalog, std::u16string_view section,
                                   std::u16string_view attributeName, std::u16string* error);

/// Табличные части справочника из текущей конфигурации (ADR-0044).
bool readCatalogTabularSections(const std::filesystem::path& databasePath,
                                std::u16string_view catalog,
                                std::vector<TabularSectionResult>* sections,
                                std::u16string* error);

/// Добавляет реквизит в справочник.
///
/// Пишется **неприменённая** конфигурация (`CONFIGSAVE`): добавление
/// реквизита меняет физическую таблицу, а её перестраивает платформа при
/// обновлении конфигурации базы данных.  Применённая `CONFIG` не меняется —
/// это то же состояние, что после сохранения конфигурации в конфигураторе
/// 1С без «Обновить конфигурацию базы данных» (ADR-0041).
bool addCatalogAttribute(v8::storage::DatabaseEditor& editor, const CatalogAttributeDraft& draft,
                         AttributeResult* result, std::u16string* error);

/// Меняет имя, синоним, комментарий или тип существующего реквизита.  Правило
/// то же: правка идёт в неприменённую конфигурацию.
bool updateCatalogAttribute(v8::storage::DatabaseEditor& editor,
                            const CatalogAttributeUpdate& update, AttributeResult* result,
                            std::u16string* error);

/// Удаляет реквизит из справочника в неприменённой конфигурации.  Как и
/// добавление, меняет только метаданные: физическое поле таблицы убирает
/// применение конфигурации (своё — ADR-0043, иначе платформа).
bool removeCatalogAttribute(v8::storage::DatabaseEditor& editor, std::u16string_view catalog,
                            std::u16string_view attributeName, std::u16string* error);

/// Зарезервированные имена реквизитов документа: стандартные поля таблицы
/// документа (`Ссылка`, `Дата`, `Номер`, `Проведен`, …).  Платформа отвергает
/// их переопределение (замер 8.3.27: «Недопустимое имя реквизита - Дата»).
bool isReservedDocumentAttributeName(std::u16string_view name);

/// Реквизит документа: та же коллекция `45e46cbc-…`, что у справочника, но
/// элемент описателя другой.  Документ — первый вид, который пишется в
/// **применённую** конфигурацию и сразу перестраивает свою таблицу
/// `_Document<номер>`: без этого созданный документ остаётся без полей
/// (ADR-0115).
struct DocumentAttributeDraft {
    std::u16string document;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    AttributeKind kind = AttributeKind::String;
    std::uint32_t length = 20;
    std::uint32_t digits = 10;
    std::uint32_t fraction = 2;
    /// Цель ссылки: `Catalog.<имя>` или `Document.<имя>`; несколько целей
    /// через `;`/`,` — для составного типа.
    std::u16string referenceName;
    std::vector<std::u16string> referenceNames;
};

struct DocumentAttributeUpdate {
    std::u16string document;
    std::u16string name;
    std::optional<std::u16string> newName;
    std::optional<std::u16string> synonym;
    std::optional<std::u16string> comment;
    std::optional<AttributeKind> kind;
    std::optional<std::uint32_t> length;
    std::optional<std::uint32_t> digits;
    std::optional<std::uint32_t> fraction;
    std::optional<std::u16string> referenceName;
};

/// Реквизиты документа из текущей конфигурации (`CONFIGSAVE`, если он есть,
/// иначе `CONFIG`) — как их видит конфигуратор.
bool listDocumentAttributes(const std::filesystem::path& databasePath,
                            std::u16string_view document,
                            std::vector<AttributeResult>* attributes, std::u16string* error);

/// Добавляет реквизит документа и применяет конфигурацию сама: поле
/// `_Fld<номер>`, запись `DBSCHEMA`, строка `DBNames` (ADR-0115).
bool addDocumentAttribute(v8::storage::DatabaseEditor& editor,
                          const DocumentAttributeDraft& draft, AttributeResult* result,
                          std::u16string* error);

/// Меняет имя, синоним, комментарий или тип реквизита документа; физическое
/// поле перестраивается тем же применением.
bool updateDocumentAttribute(v8::storage::DatabaseEditor& editor,
                             const DocumentAttributeUpdate& update, AttributeResult* result,
                             std::u16string* error);

/// Удаляет реквизит документа: поле таблицы, запись `DBSCHEMA`, элемент
/// описателя.  Строка `DBNames` остаётся, как и у справочника (ADR-0043).
bool removeDocumentAttribute(v8::storage::DatabaseEditor& editor,
                             std::u16string_view document,
                             std::u16string_view attributeName, std::u16string* error);

/// Табличная часть документа: элемент коллекции `21c53e09-…` (у справочника
/// коллекция другая — `932159f9-…`, ADR-0044) и своя физическая таблица
/// `_Document<номер>_VT<VT>` (замер 8.3.27, ADR-0116).
struct DocumentTabularSectionInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    /// Номера из `DBNames`: `{uuid,"VT",N}` и `{uuid,"LineNo",N}`.
    std::uint32_t tableNumber = 0;
    std::uint32_t lineNumber = 0;
    std::u16string tableName;  ///< «_Document75_VT180»
    std::vector<AttributeResult> attributes;
};

/// Заготовка новой табличной части документа: имя, синоним, комментарий и
/// реквизиты строки (поле `document` не используется — его задаёт вызов).
struct DocumentTabularSectionDraft {
    std::u16string document;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::vector<DocumentAttributeDraft> attributes;
};

/// Табличные части документа из текущей конфигурации: `CONFIGSAVE`, если он
/// не пуст, иначе `CONFIG` — как их видит конфигуратор.
bool listDocumentTabularSections(const std::filesystem::path& databasePath,
                                 std::u16string_view document,
                                 std::vector<DocumentTabularSectionInfo>* sections,
                                 std::u16string* error);

/// Разбор табличных частей документа по готовым текстам — для тестов и для
/// применения, где тексты уже прочитаны.
bool parseDocumentTabularSectionsText(std::u16string_view documentText,
                                      std::u16string_view documentUuid,
                                      std::u16string_view dbNamesText,
                                      std::vector<DocumentTabularSectionInfo>* sections,
                                      std::u16string* error);

/// Создаёт табличную часть документа и применяет конфигурацию сама: таблица
/// `_Document<номер>_VT<VT>`, запись `DBSCHEMA`, строки `DBNames` (ADR-0116).
bool addDocumentTabularSection(v8::storage::DatabaseEditor& editor,
                               const DocumentTabularSectionDraft& draft,
                               DocumentTabularSectionInfo* result, std::u16string* error);

/// Удаляет табличную часть из описателя.  Физическую таблицу платформа не
/// удаляет (замер ADR-0044), поэтому своё применение её тоже не трогает.
bool removeDocumentTabularSection(v8::storage::DatabaseEditor& editor,
                                  std::u16string_view document,
                                  std::u16string_view section, std::u16string* error);

/// Добавляет, меняет и удаляет реквизит табличной части документа; поле
/// таблицы перестраивает то же применение (ADR-0116).
bool addDocumentTabularAttribute(v8::storage::DatabaseEditor& editor,
                                 std::u16string_view document, std::u16string_view section,
                                 const DocumentAttributeDraft& draft, AttributeResult* result,
                                 std::u16string* error);
bool updateDocumentTabularAttribute(v8::storage::DatabaseEditor& editor,
                                    std::u16string_view document, std::u16string_view section,
                                    const DocumentAttributeUpdate& update,
                                    AttributeResult* result, std::u16string* error);
bool removeDocumentTabularAttribute(v8::storage::DatabaseEditor& editor,
                                    std::u16string_view document, std::u16string_view section,
                                    std::u16string_view attributeName, std::u16string* error);

/// Форма документа: коллекция `fb880e93-47d7-4127-9357-a20e69c17545`.  Платформа
/// хранит её так же, как у справочника и плана обмена: UUID формы в списке
/// описателя и пара файлов `CONFIG` — `<uuid>` (описатель) и `<uuid>.0` (payload
/// управляемой формы с UUID типа документа, ADR-0165).
struct DocumentFormDraft {
    std::u16string document;
    std::u16string name;
    std::u16string synonym;
    /// Необязательная форма этого же документа, раскладка которой копируется.
    std::u16string sourceForm;
};

struct DocumentFormInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
};

struct DocumentFormUpdate {
    std::u16string document;
    std::u16string name;
    std::u16string newName;
    std::u16string synonym;
    bool updateSynonym = true;
};

/// Пустая форма документа сразу применяется нативно: документ не зависит от
/// платформы (ADR-0115), поэтому список форм и файлы формы переносятся в
/// `CONFIG` тем же применением.
bool addDocumentForm(v8::storage::DatabaseEditor& editor, const DocumentFormDraft& draft,
                     std::u16string* uuid, std::u16string* error);
bool listDocumentForms(const std::filesystem::path& databasePath, std::u16string_view document,
                       std::vector<DocumentFormInfo>* forms, std::u16string* error);
bool updateDocumentForm(v8::storage::DatabaseEditor& editor, const DocumentFormUpdate& update,
                        std::u16string* error);
bool removeDocumentForm(v8::storage::DatabaseEditor& editor, std::u16string_view document,
                        std::u16string_view name, std::u16string* error);

/// Графа журнала документов: элемент коллекции `5aee69df-…`, который ссылается
/// на реквизиты зарегистрированных документов путями
/// `Document.<имя>.Attribute.<имя>` (замер 8.3.27, ADR-0117).  Поле физической
/// таблицы журнала строится по типу этих реквизитов, поэтому все цели одной
/// графы обязаны иметь один и тот же тип.
struct DocumentJournalColumnInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    /// Признак `Indexing` платформы.  Чтение поддержано, запись — следующий шаг:
    /// индексируемая графа добавляет в таблицу журнала индекс `ByField`.
    bool indexed = false;
    /// Пути целей в том виде, в каком их пишет пользователь.
    std::vector<std::u16string> references;
};

/// Заготовка новой графы журнала: имя, синоним, комментарий и пути целей.
struct DocumentJournalColumnDraft {
    std::u16string journal;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::vector<std::u16string> references;
};

struct DocumentJournalColumnUpdate {
    std::u16string journal;
    std::u16string name;
    std::optional<std::u16string> newName;
    std::optional<std::u16string> synonym;
    std::optional<std::u16string> comment;
    /// Полная замена состава целей, если задано.
    std::optional<std::vector<std::u16string>> references;
};

/// Графы журнала из текущей конфигурации (`CONFIGSAVE`, если он не пуст,
/// иначе `CONFIG`) — как их видит конфигуратор.
bool listDocumentJournalColumns(const std::filesystem::path& databasePath,
                                std::u16string_view journal,
                                std::vector<DocumentJournalColumnInfo>* columns,
                                std::u16string* error);

/// Добавляет графу и применяет конфигурацию сама: поле
/// `_FLD<номер>`, запись `DBSCHEMA`, строка `DBNames` (ADR-0117).
bool addDocumentJournalColumn(v8::storage::DatabaseEditor& editor,
                              const DocumentJournalColumnDraft& draft,
                              DocumentJournalColumnInfo* result, std::u16string* error);

/// Меняет имя, синоним, комментарий или состав целей графы; поле таблицы
/// перестраивается тем же применением.
bool updateDocumentJournalColumn(v8::storage::DatabaseEditor& editor,
                                 const DocumentJournalColumnUpdate& update,
                                 DocumentJournalColumnInfo* result, std::u16string* error);

/// Удаляет графу: поле таблицы и запись `DBSCHEMA`; строка `DBNames`
/// остаётся, как и у остальных коллекций (ADR-0043).
bool removeDocumentJournalColumn(v8::storage::DatabaseEditor& editor,
                                 std::u16string_view journal,
                                 std::u16string_view columnName, std::u16string* error);

/// Записывает текст модуля объекта или менеджера справочника.
///
/// Модуль хранится элементом `<uuid>.0` / `<uuid>.3`: вложенный контейнер
/// `1C:V8` 1.5 с двумя элементами, `info` (флаги модуля, 15 байт) и `text`
/// (UTF-8 с BOM, без сжатия).  Правка пересобирает только этот контейнер;
/// `info` сохраняется байт в байт, остальные файлы `CONFIG` не меняются.
/// Если модуля не было, создаётся элемент с `info` `{3,1,0,"",0}` — ровно
/// такой платформа пишет для впервые сохранённого модуля (ADR-0040).
/// Флаги общего модуля (порядок чисел в дескрипторе измерен на 8.3.27):
/// `1` ClientOrdinaryApplication, `2` Server, `3` ExternalConnection,
/// `4` Privileged, `5` Global, `6` ClientManagedApplication,
/// `7` ReturnValuesReuse (0/1/2), `8` ServerCall.
struct CommonModuleFlags {
    bool clientOrdinary = true;
    bool server = false;
    bool externalConnection = false;
    bool privileged = false;
    bool global = false;
    bool clientManaged = false;
    /// 0 — не использовать, 1 — в рамках вызова, 2 — в рамках сеанса.
    std::uint32_t returnValuesReuse = 0;
    bool serverCall = false;
};

/// Черновик общего модуля: имя, синоним, комментарий, текст и флаги.
struct CommonModuleDraft {
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::u16string moduleText;
    CommonModuleFlags flags;
};

/// Свойства существующего общего модуля для правки: не заданные поля не
/// меняются.
struct CommonModuleUpdate {
    std::u16string name;
    std::optional<std::u16string> newName;
    std::optional<std::u16string> synonym;
    std::optional<std::u16string> comment;
    std::optional<CommonModuleFlags> flags;
};

struct CommonModuleResult {
    std::u16string uuid;
    std::u16string name;
    std::u16string moduleElement;  ///< `<uuid>.0`
    /// Конфигурации в базе не было, и она создана этой же записью (ADR-0033).
    bool configurationCreated = false;
    /// Сколько производных кэшей `PARAMS` сброшено при создании конфигурации.
    std::size_t cachesReset = 0;
};

/// Создаёт общий модуль в конфигурации: файл объекта, файл модуля `.0`,
/// запись в списке класса `Общие модули` и версии обоих файлов.
///
/// Пустая база без конфигурации получает её этой же записью, как
/// `addEmptyCatalog`: общий модуль — такая же первая правка, как справочник
/// (ADR-0033).  `configurationCreated` сообщает, что база была инициализирована.
bool addCommonModule(v8::storage::DatabaseEditor& editor, const CommonModuleDraft& draft,
                     CommonModuleResult* result, std::u16string* error);

/// Записывает текст модуля общего модуля (тот же контейнер 1.5, что у
/// модулей справочников).
bool updateCommonModule(v8::storage::DatabaseEditor& editor, std::u16string_view name,
                        std::u16string_view text, ModuleUpdateResult* result,
                        std::u16string* error);

/// Читает текст модуля общего модуля из текущей конфигурации.
bool readCommonModule(const std::filesystem::path& databasePath, std::u16string_view name,
                      std::u16string* text, std::u16string* error);

/// Удаляет общий модуль: файлы `<uuid>` и `<uuid>.0`, запись в списке класса
/// и версии обоих файлов.
bool removeCommonModule(v8::storage::DatabaseEditor& editor, std::u16string_view name,
                        std::u16string* error);

/// Чтение корневого модуля конфигурации («Модуль управляемого приложения»,
/// «Модуль сеанса», «Модуль внешнего соединения», «Модуль обычного
/// приложения»).  Элемент называется `<uuid конфигурации>.<слот>`; если его
/// нет, `present` = false, но имя элемента всё равно заполняется.  В файловой
/// базе без конфигурации вызов тоже успешен: `present` = false, а имя элемента
/// пустое — оно появится вместе с конфигурацией при первой записи (ADR-0085).
struct RootModuleReadResult {
    std::u16string elementName;
    std::u16string text;
    bool present = false;
};
bool readRootModule(const std::filesystem::path& databasePath, cf::RootModuleKind kind,
                    RootModuleReadResult* result, std::u16string* error);

/// Запись корневого модуля: создаёт элемент `<uuid>.<слот>` с контейнером 1.5
/// (`info` + `text`) и записью в `versions` либо обновляет существующий.
/// Пустая база без конфигурации получает её этой же записью (ADR-0033).
struct RootModuleWriteResult {
    std::u16string elementName;
    std::u16string text;
    bool created = false;
    /// Конфигурации в базе не было, и она создана этой же записью.
    bool configurationCreated = false;
    /// Сколько производных кэшей `PARAMS` сброшено при создании конфигурации.
    std::size_t cachesReset = 0;
};
bool updateRootModule(v8::storage::DatabaseEditor& editor, cf::RootModuleKind kind,
                      std::u16string_view text, RootModuleWriteResult* result,
                      std::u16string* error);

/// Параметр сеанса: коллекция `24c43748-c938-45d0-8d14-01424a72b11e`.
/// Физической таблицы нет — объект живёт только в конфигурации.
struct SessionParameterDraft {
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    AttributeKind kind = AttributeKind::String;
    /// Для строки не используется: параметр сеанса хранит строку без предела.
    std::uint32_t length = 0;
    std::uint32_t digits = 10;
    std::uint32_t fraction = 2;
    /// Цель ссылки; допускается список через запятую, как у реквизита.
    std::u16string referenceName;
};

struct SessionParameterInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    AttributeKind kind = AttributeKind::String;
    std::uint32_t length = 0;
    std::uint32_t digits = 0;
    std::uint32_t fraction = 0;
    std::u16string typeText;
    std::vector<std::u16string> referenceTypeUuids;
    std::vector<std::u16string> referenceNames;
};

struct SessionParameterResult {
    std::u16string uuid;
    std::u16string name;
    /// Конфигурации в базе не было, и она создана этой же записью (ADR-0033).
    bool configurationCreated = false;
    /// Сколько производных кэшей `PARAMS` сброшено при создании конфигурации.
    std::size_t cachesReset = 0;
};

/// Создаёт параметр сеанса в применённой конфигурации.
///
/// Пустая база без конфигурации получает её этой же записью, как
/// `addEmptyCatalog` (ADR-0033).
bool addSessionParameter(v8::storage::DatabaseEditor& editor,
                         const SessionParameterDraft& draft,
                         SessionParameterResult* result, std::u16string* error);

/// Все параметры сеанса применённой конфигурации.
bool listSessionParameters(const std::filesystem::path& databasePath,
                           std::vector<SessionParameterInfo>* parameters,
                           std::u16string* error);

/// Правка параметра по uuid: имя, синоним, комментарий и тип.  Пустые
/// newName/synonym/comment означают «оставить как есть»; type всегда
/// перезаписывается значением из update.
struct SessionParameterUpdate {
    std::u16string uuid;
    std::u16string newName;
    std::u16string synonym;
    std::u16string comment;
    AttributeKind kind = AttributeKind::String;
    std::uint32_t length = 0;
    std::uint32_t digits = 10;
    std::uint32_t fraction = 2;
    std::u16string referenceName;
    /// Готовые uuid типов: используются, когда имя цели неизвестно (правка
    /// существующей ссылки без обратного поиска).
    std::vector<std::u16string> referenceTypeUuids;
};
bool updateSessionParameter(v8::storage::DatabaseEditor& editor,
                            const SessionParameterUpdate& update,
                            SessionParameterResult* result, std::u16string* error);

/// Общий реквизит: коллекция `15794563-ccec-41f6-a83c-ec5f7b9a5bc1`.
/// Физической таблицы у самого объекта нет — его поля добавляются в таблицы
/// объектов состава при применении конфигурации.
struct CommonAttributeDraft {
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    AttributeKind kind = AttributeKind::String;
    std::uint32_t length = 50;
    std::uint32_t digits = 10;
    std::uint32_t fraction = 2;
    /// Для `Reference`: имя справочника-цели (допускается список через запятую).
    std::u16string referenceName;
    /// Состав: имена справочников, в таблицы которых добавляется реквизит.
    std::vector<std::u16string> content;
    /// Автоиспользование в объектах состава.
    bool autoUse = true;
};

struct CommonAttributeInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    AttributeKind kind = AttributeKind::String;
    std::uint32_t length = 0;
    std::uint32_t digits = 0;
    std::uint32_t fraction = 0;
    std::u16string typeText;
    /// UUID типов ссылки (для диалога правки).
    std::vector<std::u16string> referenceTypeUuids;
    /// Состав: UUID объектов и их имена (справочники).
    std::vector<std::u16string> contentUuids;
    std::vector<std::u16string> contentNames;
    bool autoUse = true;
};

struct CommonAttributeResult {
    std::u16string uuid;
    std::u16string name;
    bool configurationCreated = false;
    std::size_t cachesReset = 0;
};

/// Создаёт общий реквизит в применённой конфигурации.  Пустая база получает
/// первую конфигурацию этой же записью, как остальные объекты (ADR-0033).
bool addCommonAttribute(v8::storage::DatabaseEditor& editor,
                        const CommonAttributeDraft& draft,
                        CommonAttributeResult* result, std::u16string* error);

/// Все общие реквизиты применённой конфигурации.
bool listCommonAttributes(const std::filesystem::path& databasePath,
                          std::vector<CommonAttributeInfo>* attributes,
                          std::u16string* error);

struct CommonAttributeUpdate {
    std::u16string uuid;
    std::u16string newName;
    std::u16string synonym;
    std::u16string comment;
    std::optional<AttributeKind> kind;
    std::optional<std::uint32_t> length;
    std::optional<std::uint32_t> digits;
    std::optional<std::uint32_t> fraction;
    std::u16string referenceName;
    /// Сохранённые UUID типов ссылки: позволяют менять синоним/комментарий,
    /// не выбирая справочник заново.
    std::vector<std::u16string> referenceTypeUuids;
    /// Новый состав; `std::nullopt` — не менять существующий.
    std::optional<std::vector<std::u16string>> content;
    std::optional<bool> autoUse;
};

/// Меняет имя, синоним, комментарий, тип или состав (Content) общего
/// реквизита.  В составе пока поддерживаются справочники целиком.
bool updateCommonAttribute(v8::storage::DatabaseEditor& editor,
                           const CommonAttributeUpdate& update,
                           CommonAttributeResult* result, std::u16string* error);

/// Удаляет общий реквизит: описатель, запись в списке класса и `versions`.
/// Кэши состава сбрасываются, как при создании.
bool removeCommonAttribute(v8::storage::DatabaseEditor& editor, std::u16string_view uuid,
                           std::u16string* error);

/// План обмена: коллекция `857c4a91-e5f4-4fac-86ec-787626f1c108`.  Это
/// самостоятельный объект метаданных: у него есть собственные узлы и
/// реквизиты.  Физическую таблицу узлов `_Node<NN>` движок создаёт тем же
/// применением, что и описатель (ADR-0122).
/// Один объект состава плана обмена.  `metadata` — путь вида
/// `Catalog.Номенклатура`; `uuid` заполняется при чтении и позволяет сохранить
/// состав, даже если объект не удалось распознать по имени.
struct ExchangePlanContentItem {
    std::u16string metadata;
    std::u16string uuid;
    bool autoRecord = false;
};

struct ExchangePlanDraft {
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::uint32_t codeLength = 9;
    std::uint32_t descriptionLength = 150;
    /// План обмена для распределённой информационной базы.
    bool distributedInfoBase = false;
    /// Регистрировать изменения конфигурации в плане обмена.
    bool includeConfigurationExtensions = false;
    /// Состав: объекты-участники обмена.
    std::vector<ExchangePlanContentItem> content;
};

struct ExchangePlanInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::uint32_t codeLength = 9;
    std::uint32_t descriptionLength = 150;
    bool distributedInfoBase = false;
    bool includeConfigurationExtensions = false;
    std::vector<ExchangePlanContentItem> content;
};

struct ExchangePlanResult {
    std::u16string uuid;
    std::u16string name;
    /// Физическая таблица узлов плана: `_Node<NN>` (номер — в `DBNames`).
    std::u16string tableName;
    std::uint32_t tableNumber = 0;
    bool configurationCreated = false;
    std::size_t cachesReset = 0;
};

/// Создаёт план обмена в применённой конфигурации.
bool addExchangePlan(v8::storage::DatabaseEditor& editor, const ExchangePlanDraft& draft,
                     ExchangePlanResult* result, std::u16string* error);

/// Все планы обмена применённой конфигурации.
bool listExchangePlans(const std::filesystem::path& databasePath,
                       std::vector<ExchangePlanInfo>* plans, std::u16string* error);

/// Правка свойств плана обмена; пустые optionals оставляют значение как есть.
struct ExchangePlanUpdate {
    std::u16string uuid;
    std::optional<std::u16string> name;
    std::optional<std::u16string> synonym;
    std::optional<std::u16string> comment;
    std::optional<std::uint32_t> codeLength;
    std::optional<std::uint32_t> descriptionLength;
    std::optional<bool> distributedInfoBase;
    std::optional<bool> includeConfigurationExtensions;
    /// Новый состав; `std::nullopt` — не менять существующий.
    std::optional<std::vector<ExchangePlanContentItem>> content;
};

/// Меняет свойства плана обмена, не затрагивая его состав.
bool updateExchangePlan(v8::storage::DatabaseEditor& editor, const ExchangePlanUpdate& update,
                        ExchangePlanResult* result, std::u16string* error);

/// Удаляет план обмена: описатель, запись в списке класса и `versions`.
bool removeExchangePlan(v8::storage::DatabaseEditor& editor, std::u16string_view uuid,
                        std::u16string* error);

/// Реквизит плана обмена: коллекция `1a1b4fea-e093-470d-94ff-1d2f16cda2ab`.
struct ExchangePlanAttributeDraft {
    std::u16string plan;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    AttributeKind kind = AttributeKind::String;
    std::uint32_t length = 20;
    std::uint32_t digits = 10;
    std::uint32_t fraction = 2;
    std::u16string referenceName;
    std::vector<std::u16string> referenceNames;
};

struct ExchangePlanAttributeUpdate {
    std::u16string plan;
    std::u16string name;
    std::optional<std::u16string> newName;
    std::optional<std::u16string> synonym;
    std::optional<std::u16string> comment;
    std::optional<AttributeKind> kind;
    std::optional<std::uint32_t> length;
    std::optional<std::uint32_t> digits;
    std::optional<std::uint32_t> fraction;
    std::optional<std::u16string> referenceName;
};

/// Реквизиты плана обмена из текущей конфигурации (CONFIGSAVE или CONFIG).
bool listExchangePlanAttributes(const std::filesystem::path& databasePath,
                                std::u16string_view plan,
                                std::vector<AttributeResult>* attributes, std::u16string* error);

/// Добавляет реквизит в неприменённую конфигурацию; структуру таблицы узлов
/// создаёт платформа при применении конфигурации.
bool addExchangePlanAttribute(v8::storage::DatabaseEditor& editor,
                              const ExchangePlanAttributeDraft& draft,
                              AttributeResult* result, std::u16string* error);

/// Меняет имя, синоним, комментарий или тип реквизита плана обмена.
bool updateExchangePlanAttribute(v8::storage::DatabaseEditor& editor,
                                 const ExchangePlanAttributeUpdate& update,
                                 AttributeResult* result, std::u16string* error);

/// Удаляет реквизит плана обмена из неприменённой конфигурации.
bool removeExchangePlanAttribute(v8::storage::DatabaseEditor& editor, std::u16string_view plan,
                                 std::u16string_view attributeName, std::u16string* error);

/// Форма плана обмена: коллекция `87c509ab-3d38-4d67-b379-aca796298578`.
struct ExchangePlanFormDraft {
    std::u16string plan;
    std::u16string name;
    std::u16string synonym;
    /// Необязательная форма этого же плана, раскладка которой копируется.
    std::u16string sourceForm;
};

struct ExchangePlanFormInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
};

struct ExchangePlanFormUpdate {
    std::u16string plan;
    std::u16string name;
    std::u16string newName;
    std::u16string synonym;
    bool updateSynonym = true;
};

/// Пустые формы плана обмена сразу применяются нативно (ADR-0095).
bool addExchangePlanForm(v8::storage::DatabaseEditor& editor,
                         const ExchangePlanFormDraft& draft, std::u16string* uuid,
                         std::u16string* error);
bool listExchangePlanForms(const std::filesystem::path& databasePath, std::u16string_view plan,
                           std::vector<ExchangePlanFormInfo>* forms, std::u16string* error);
bool updateExchangePlanForm(v8::storage::DatabaseEditor& editor,
                            const ExchangePlanFormUpdate& update, std::u16string* error);
bool removeExchangePlanForm(v8::storage::DatabaseEditor& editor, std::u16string_view plan,
                            std::u16string_view name, std::u16string* error);

struct ExchangePlanTabularSectionInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::uint32_t tableNumber = 0;
    std::u16string tableName;
    std::vector<AttributeResult> attributes;
};

struct ExchangePlanTabularSectionDraft {
    std::u16string plan;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
};

/// Создаёт пустую табличную часть плана обмена сразу в применённой
/// конфигурации, вместе с физической таблицей и `DBSCHEMA`/`DBNames`.
bool addExchangePlanTabularSection(v8::storage::DatabaseEditor& editor,
                                   const ExchangePlanTabularSectionDraft& draft,
                                   ExchangePlanTabularSectionInfo* result,
                                   std::u16string* error);
bool listExchangePlanTabularSections(const std::filesystem::path& databasePath,
                                     std::u16string_view plan,
                                     std::vector<ExchangePlanTabularSectionInfo>* sections,
                                     std::u16string* error);
bool removeExchangePlanTabularSection(v8::storage::DatabaseEditor& editor,
                                      std::u16string_view plan, std::u16string_view section,
                                      std::u16string* error);

/// Добавляет реквизит в табличную часть плана обмена; поле, `DBSCHEMA` и
/// `DBNames` перестраиваются нативно.
bool addExchangePlanTabularAttribute(v8::storage::DatabaseEditor& editor,
                                     std::u16string_view plan, std::u16string_view section,
                                     const CatalogAttributeDraft& draft,
                                     AttributeResult* result, std::u16string* error);
bool removeExchangePlanTabularAttribute(v8::storage::DatabaseEditor& editor,
                                        std::u16string_view plan, std::u16string_view section,
                                        std::u16string_view attributeName,
                                        std::u16string* error);

struct ExchangePlanCommandInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
};

struct ExchangePlanCommandDraft {
    std::u16string plan;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
};

struct ExchangePlanCommandUpdate {
    std::u16string plan;
    std::u16string name;
    std::u16string newName;
    std::u16string synonym;
    std::u16string comment;
    bool updateSynonym = true;
    bool updateComment = true;
};

/// Команды плана обмена: коллекция `d5207c64-11d5-4d46-bba2-55b7b07ff4eb`,
/// запись сразу в применённую конфигурацию (ADR-0097).
bool addExchangePlanCommand(v8::storage::DatabaseEditor& editor,
                            const ExchangePlanCommandDraft& draft, std::u16string* uuid,
                            std::u16string* error);
bool listExchangePlanCommands(const std::filesystem::path& databasePath,
                              std::u16string_view plan,
                              std::vector<ExchangePlanCommandInfo>* commands,
                              std::u16string* error);
bool updateExchangePlanCommand(v8::storage::DatabaseEditor& editor,
                               const ExchangePlanCommandUpdate& update, std::u16string* error);
bool removeExchangePlanCommand(v8::storage::DatabaseEditor& editor, std::u16string_view plan,
                               std::u16string_view name, std::u16string* error);

/// Критерий отбора: объект `3e7bfcc0-…` с типом-ссылкой и составом полей.
struct FilterCriterionInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    /// Цели типа в виде `Catalog.<Имя>`; у неизвестного типа — `#<uuid>`.
    std::vector<std::u16string> types;
    /// Поля состава в виде `Catalog.<Имя>.Attribute.<Реквизит>`; для
    /// нераспознанного элемента — `#<uuid>`.
    std::vector<std::u16string> content;
};

struct FilterCriterionDraft {
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::vector<std::u16string> types;
    std::vector<std::u16string> content;
};

struct FilterCriterionUpdate {
    std::u16string name;
    std::u16string newName;
    std::u16string synonym;
    std::u16string comment;
    std::vector<std::u16string> types;
    std::vector<std::u16string> content;
    bool updateSynonym = true;
    bool updateComment = true;
    /// Меняются только при явно переданных значениях: иначе правка имени
    /// не должна стирать тип и состав.
    bool updateTypes = false;
    bool updateContent = false;
};

struct FilterCriterionResult {
    std::u16string uuid;
    std::u16string name;
    bool configurationCreated = false;
    std::size_t cachesReset = 0;
};

/// Создаёт критерий отбора в применённой конфигурации (ADR-0100).
bool addFilterCriterion(v8::storage::DatabaseEditor& editor,
                        const FilterCriterionDraft& draft, FilterCriterionResult* result,
                        std::u16string* error);
bool readFilterCriterion(const std::filesystem::path& databasePath, std::u16string_view name,
                         FilterCriterionInfo* info, std::u16string* error);
bool listFilterCriteria(const std::filesystem::path& databasePath,
                         std::vector<FilterCriterionInfo>* criteria, std::u16string* error);
bool updateFilterCriterion(v8::storage::DatabaseEditor& editor,
                           const FilterCriterionUpdate& update, FilterCriterionResult* result,
                           std::u16string* error);
bool removeFilterCriterion(v8::storage::DatabaseEditor& editor, std::u16string_view name,
                           std::u16string* error);

/// Подписка на событие: объект `4e828da6-…` с источниками и обработчиком.
/// Источники задаются как `Catalog.<Имя>`, `Document.<Имя>` или набор типов
/// (`CatalogObject` и т. п.); обработчик — `CommonModule.<Имя>.<Метод>`.
struct EventSubscriptionInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::vector<std::u16string> sources;
    std::u16string event;
    std::u16string handler;
};

struct EventSubscriptionDraft {
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::vector<std::u16string> sources;
    std::u16string event;
    std::u16string handler;
};

struct EventSubscriptionUpdate {
    std::u16string name;
    std::u16string newName;
    std::u16string synonym;
    std::u16string comment;
    std::vector<std::u16string> sources;
    std::u16string event;
    std::u16string handler;
    bool updateSynonym = true;
    bool updateComment = true;
    bool updateSources = false;
    bool updateEvent = false;
    bool updateHandler = false;
};

struct EventSubscriptionResult {
    std::u16string uuid;
    std::u16string name;
    bool configurationCreated = false;
    std::size_t cachesReset = 0;
};

bool addEventSubscription(v8::storage::DatabaseEditor& editor,
                          const EventSubscriptionDraft& draft,
                          EventSubscriptionResult* result, std::u16string* error);
bool readEventSubscription(const std::filesystem::path& databasePath,
                           std::u16string_view name, EventSubscriptionInfo* info,
                           std::u16string* error);
bool listEventSubscriptions(const std::filesystem::path& databasePath,
                            std::vector<EventSubscriptionInfo>* subscriptions,
                            std::u16string* error);
bool updateEventSubscription(v8::storage::DatabaseEditor& editor,
                             const EventSubscriptionUpdate& update,
                             EventSubscriptionResult* result, std::u16string* error);
bool removeEventSubscription(v8::storage::DatabaseEditor& editor, std::u16string_view name,
                             std::u16string* error);

/// Расписание регламентного задания (ADR-0102).  Пустые дата и время означают
/// значения платформы по умолчанию: `0001-01-01` и `00:00:00`.  Поля повторяют
/// свойства расписания 1С: окно дня, повтор внутри дня, дни недели, число и
/// неделя месяца, месяцы и период в неделях/днях.
struct ScheduledJobSchedule {
    std::u16string beginDate;
    std::u16string endDate;
    std::u16string beginTime;
    std::u16string endTime;
    std::u16string completionTime;
    int completionInterval = 0;
    int repeatPeriodInDay = 0;
    int repeatPause = 0;
    std::vector<int> weekDays;
    int weekDayInMonth = 0;
    int dayInMonth = 0;
    int weeksPeriod = 1;
    int daysRepeatPeriod = 0;
    std::vector<int> months;
};

/// Расписание, которое платформа ставит новому заданию: каждый день, повтор
/// каждые 1800 секунд, все дни недели и все месяцы.
ScheduledJobSchedule defaultScheduledJobSchedule();

/// Регламентное задание: объект `11bdaf85-…` с методом общего модуля, флагами
/// использования и предопределённости, счётчиками повторов и расписанием.
struct ScheduledJobInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::u16string key;
    std::u16string description;
    /// `CommonModule.<Модуль>.<Метод>`; у неизвестного модуля — `#<uuid>.<метод>`.
    std::u16string method;
    bool use = true;
    bool predefined = false;
    int restartCountOnFailure = 0;
    int restartIntervalOnFailure = 0;
    ScheduledJobSchedule schedule;
};

struct ScheduledJobDraft {
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::u16string key;
    std::u16string description;
    std::u16string method;
    bool use = true;
    bool predefined = false;
    int restartCountOnFailure = 0;
    int restartIntervalOnFailure = 0;
    ScheduledJobSchedule schedule = defaultScheduledJobSchedule();
};

struct ScheduledJobUpdate {
    std::u16string name;
    std::u16string newName;
    std::u16string synonym;
    std::u16string comment;
    std::u16string key;
    std::u16string description;
    std::u16string method;
    bool use = true;
    bool predefined = false;
    int restartCountOnFailure = 0;
    int restartIntervalOnFailure = 0;
    ScheduledJobSchedule schedule;
    bool updateSynonym = false;
    bool updateComment = false;
    bool updateKey = false;
    bool updateDescription = false;
    bool updateMethod = false;
    bool updateUse = false;
    bool updatePredefined = false;
    bool updateRestart = false;
    bool updateSchedule = false;
};

struct ScheduledJobResult {
    std::u16string uuid;
    std::u16string name;
    bool configurationCreated = false;
    std::size_t cachesReset = 0;
};

bool addScheduledJob(v8::storage::DatabaseEditor& editor, const ScheduledJobDraft& draft,
                     ScheduledJobResult* result, std::u16string* error);
bool readScheduledJob(const std::filesystem::path& databasePath, std::u16string_view name,
                      ScheduledJobInfo* info, std::u16string* error);
bool listScheduledJobs(const std::filesystem::path& databasePath,
                       std::vector<ScheduledJobInfo>* jobs, std::u16string* error);
bool updateScheduledJob(v8::storage::DatabaseEditor& editor, const ScheduledJobUpdate& update,
                        ScheduledJobResult* result, std::u16string* error);
bool removeScheduledJob(v8::storage::DatabaseEditor& editor, std::u16string_view name,
                        std::u16string* error);

/// Человекочитаемая сводка расписания для списков CLI и подсказок UI.
std::u16string scheduledJobScheduleText(const ScheduledJobSchedule& schedule);

/// Текст модуля команды плана (`<uuid команды>.2`).  `present == false` —
/// элемента в `CONFIG` нет; 1С показывает такой модуль пустым.
bool readExchangePlanCommandModule(const std::filesystem::path& databasePath,
                                   std::u16string_view plan, std::u16string_view command,
                                   std::u16string* text, bool* present, std::u16string* error);

/// Записывает модуль команды плана напрямую в применённую конфигурацию.
bool updateExchangePlanCommandModule(v8::storage::DatabaseEditor& editor, std::u16string_view plan,
                                     std::u16string_view command, std::u16string_view text,
                                     ModuleUpdateResult* result, std::u16string* error);

/// Читает свойства общего модуля (имя, синоним, комментарий, флаги).
bool readCommonModuleProperties(const std::filesystem::path& databasePath,
                                std::u16string_view name, CommonModuleDraft* properties,
                                std::u16string* error);

/// Меняет свойства общего модуля: имя, синоним, комментарий и флаги.  Текст
/// модуля не трогает.
bool updateCommonModuleProperties(v8::storage::DatabaseEditor& editor,
                                  const CommonModuleUpdate& update, CommonModuleDraft* result,
                                  std::u16string* error);

bool updateCatalogModule(v8::storage::DatabaseEditor& editor, std::u16string_view catalog,
                         CatalogModuleKind kind, std::u16string_view text,
                         ModuleUpdateResult* result, std::u16string* error);

/// Creates the first configuration of a file infobase, so that a base created
/// without a configuration can be edited without the platform (ADR-0033):
/// writes `root`, `version`, `versions`, the configuration object and the
/// default language into the applied `CONFIG`.
///
/// The texts come from a platform 8.3.27 template of an empty configuration
/// with one language; identifiers of the new objects are generated.  A staged
/// configuration (`CONFIGSAVE`) must be empty: its presence means the
/// configuration is being edited and the write would discard that work.
bool createInitialConfiguration(v8::storage::DatabaseEditor& editor,
                                const ConfigurationDraft& draft, ConfigurationWriteResult* result,
                                std::u16string* error);

/// Writes a new catalog (no attributes, no tabular sections, no commands, no
/// forms) into the configuration of a file infobase, leaving the database
/// structure to the platform.
///
/// The object is added to the staged configuration (`CONFIGSAVE`) together
/// with a refreshed `versions` file and object list, exactly as Designer
/// stores a configuration saved without applying it to the database.  The
/// applied `CONFIG` is not touched: the platform moves the staged copy there
/// and creates the database tables when the configuration is applied
/// (`1cv8 DESIGNER /UpdateDBCfg`), ADR-0030.  Repeated calls accumulate in the
/// staged copy until it is applied.
///
/// An empty infobase gets its first configuration from
/// `createInitialConfiguration` first: the staged copy is then built from it
/// (ADR-0033).
bool addEmptyCatalog(v8::storage::DatabaseEditor& editor, const CatalogDraft& draft,
                     CatalogWriteResult* result, std::u16string* error);

/// Итог собственного применения неприменённой конфигурации (ADR-0043).
struct ApplyResult {
    /// Сколько файлов конфигурации перенесено в `CONFIG`.
    std::size_t filesApplied = 0;
    /// Сколько реквизитов потребовало перестроения таблиц.
    std::size_t attributesAdded = 0;
    /// Сколько реквизитов удалено вместе с их физическими полями.
    std::size_t attributesRemoved = 0;
    /// Сколько новых справочников получило физические таблицы.
    std::size_t catalogsAdded = 0;
    /// Сколько новых табличных частей получило физические таблицы.
    std::size_t tabularSectionsAdded = 0;
    /// Сколько реквизитов табличных частей добавлено и удалено.
    std::size_t tabularAttributesAdded = 0;
    std::size_t tabularAttributesRemoved = 0;
};

/// Дописывает физические поля для реквизитов применённой конфигурации, у
/// которых нет записи в `DBNames` (правка записана, структура не перестроена).
bool syncConfigurationSchema(v8::storage::DatabaseEditor& editor, ApplyResult* result,
                             std::u16string* error);

/// Применяет неприменённую конфигурацию без платформы (ADR-0043): для каждого
/// нового реквизита справочника перестраивает физическую таблицу (добавляет
/// поле), дописывает `DBSCHEMA` и `DBNames` (GUID поля — UUID реквизита), затем
/// переносит файлы `CONFIGSAVE` в `CONFIG` и очищает первую.
///
/// Не поддерживается: появление новых справочников (нужна новая таблица),
/// удаление и смена типа реквизитов — для них пока нужна платформа.
bool applyStagedConfiguration(v8::storage::DatabaseEditor& editor, ApplyResult* result,
                              std::u16string* error);

/// Adds a catalog to the database completely, without the platform (ADR-0031):
/// the metadata go to the applied `CONFIG`, the physical table `_ReferenceNN`
/// is created in the file, and the `DBSCHEMA` (with its `SCHEMASTORAGE` copy)
/// and `DBNames` texts are extended.
///
/// A staged configuration (`CONFIGSAVE`) must be applied or dropped first: the
/// applied `CONFIG` is the source of the change, and the function refuses to
/// discard somebody else's pending configuration.
///
/// An empty infobase gets its first configuration from
/// `createInitialConfiguration` first, so one call turns a base created without
/// a configuration into one with a working catalog (ADR-0033).
bool applyEmptyCatalog(v8::storage::DatabaseEditor& editor, const CatalogDraft& draft,
                       CatalogWriteResult* result, std::u16string* error);


/// Metadata-only description of a new managed form of an existing catalog.
struct FormDraft {
    /// Current catalog name, e.g. `Организации`.
    std::u16string catalog;
    /// Form name, e.g. `НоваяФорма`; must be free in the catalog.
    std::u16string name;
    /// Synonym in the default language (`ru`); empty means the name.
    std::u16string synonym;
    /// Optional form of the same catalog whose layout is copied; empty means
    /// the platform's empty-form template.
    std::u16string sourceForm;
};

struct FormWriteResult {
    /// UUID of the new form (the name of its descriptor file in `CONFIG`).
    std::u16string uuid;
    /// Заготовки процедур, дописанные в модуль формы при правке событий
    /// (ADR-0193): пусто, если процедуры уже были или создание выключено.
    std::vector<std::u16string> handlersCreated;
};

/// Creates an empty managed form of an existing catalog in the staged
/// configuration (`CONFIGSAVE`), without the platform and without a dump
/// (ADR-0061).  The catalog gets the form in its form list, and two files are
/// added: the form descriptor and its binary form payload.  `CONFIGSAVE` is
/// rewritten from the current applied/staged files, so a pending edit is kept.
///
/// The payload is a platform 8.3.27 template of an empty form; only the UUID
/// of the catalog object type is substituted.  Apply the staged configuration
/// with `applyStagedConfiguration` (or the platform) to make the form visible.
bool addEmptyForm(v8::storage::DatabaseEditor& editor, const FormDraft& draft,
                  FormWriteResult* result, std::u16string* error);


/// Переименование формы и/или смена синонима без Конфигуратора.
struct FormUpdate {
    std::u16string catalog;
    std::u16string name;
    std::u16string newName;
    /// Новый синоним; пустая строка допустима.
    std::u16string synonym;
    bool updateSynonym = true;
};

/// Удаление формы из справочника без Конфигуратора.
struct FormDeleteResult {
    std::u16string uuid;
};

/// Переименовывает форму в staged-конфигурации, сохраняя UUID и payload.
bool updateForm(v8::storage::DatabaseEditor& editor, const FormUpdate& update,
                FormWriteResult* result, std::u16string* error);

/// Удаляет форму из списка форм справочника и её дескриптор/payload из
/// staged-конфигурации.  Применение — как у `addEmptyForm`.
bool removeForm(v8::storage::DatabaseEditor& editor, std::u16string_view catalog,
                std::u16string_view name, FormDeleteResult* result, std::u16string* error);


/// Добавление поля ввода в форму без Конфигуратора.
struct FormFieldDraft {
    std::u16string catalog;
    std::u16string form;
    std::u16string name;
    /// Реквизит справочника; пусто — стандартный `Код`/`Наименование`.
    std::u16string attribute;
    /// Заголовок поля; пусто — взять имя реквизита.
    std::u16string title;
};

/// Добавляет поле ввода в конец формы (перед группой «Основная») и обновляет
/// payload в staged-конфигурации.  Шаблон поля берётся из другой формы базы;
/// путь к данным — из реквизита справочника.
bool addFormField(v8::storage::DatabaseEditor& editor, const FormFieldDraft& draft,
                  FormWriteResult* result, std::u16string* error);


/// Удаление поля ввода из формы без Конфигуратора.
struct FormFieldDelete {
    std::u16string catalog;
    std::u16string form;
    std::u16string name;
};

/// Удаляет поле и его служебный UUID из payload формы; счётчик полей и
/// коллекция обновляются, остальные элементы сохраняются.
bool removeFormField(v8::storage::DatabaseEditor& editor, const FormFieldDelete& draft,
                     FormWriteResult* result, std::u16string* error);


/// Перестановка поля ввода в форме без Конфигуратора.
struct FormFieldMove {
    std::u16string catalog;
    std::u16string form;
    std::u16string name;
    /// -1 — выше, +1 — ниже.
    int offset = -1;
};

/// Меняет порядок полей в заголовке формы; служебные UUID коллекции
/// пересобираются: у всех полей, кроме последнего, UUID коллекции, у
/// последнего — UUID группы.
bool moveFormField(v8::storage::DatabaseEditor& editor, const FormFieldMove& draft,
                   FormWriteResult* result, std::u16string* error);


/// Правка свойств поля ввода без Конфигуратора.
struct FormFieldUpdate {
    std::u16string catalog;
    std::u16string form;
    std::u16string name;
    /// Новое имя поля; применяется при `rename`.
    std::u16string newName;
    bool rename = false;
    /// Заголовок поля; применяется при `updateTitle` (пустая строка — снять).
    std::u16string title;
    bool updateTitle = false;
    bool visible = true;
    bool updateVisible = false;
};

bool updateFormField(v8::storage::DatabaseEditor& editor, const FormFieldUpdate& draft,
                     FormWriteResult* result, std::u16string* error);

/// Правка свойств любого элемента формы прямо в бинарном payload.
/// Имя элемента уникально в форме; поддерживаются поля, группы, кнопки и
/// декорации.  Флаги `update*` позволяют менять только выбранные свойства —
/// инспектор объектов посылает один изменённый ключ.
/// Номер платформенного элемента стиля-шрифта в записи формы: `NormalTextFont`
/// — -31, `SmallTextFont` — -30, `LargeTextFont` — -32,
/// `ExtraLargeTextFont` — -33, `TextFont` — -20 (замер 8.3.27, ADR-0186).
/// `nullopt` — имени нет среди измеренных: элемент стиля конфигурации номера в
/// записи не имеет, и писать его нельзя.
std::optional<int> standardFontStyleCode(std::u16string_view name);

/// Имя платформенного элемента стиля-шрифта по номеру записи; пусто — номер
/// неизвестен (элемент стиля конфигурации или другая версия платформы).
std::u16string standardFontStyleName(int code);

/// Шрифт элемента формы в записи — замер 8.3.27, ADR-0186.  Платформа пишет
/// `{7, режим, …}`: режим 3 — шрифт не задан (умолчание), 2 — ссылка на
/// элемент стиля с уточнением начертаний, 0 — собственный шрифт.  У ссылки на
/// стандартный элемент стиля платформа пишет отрицательный номер элемента
/// (`NormalTextFont` — -31, `SmallTextFont` — -30, `LargeTextFont` — -32,
/// `ExtraLargeTextFont` — -33, `TextFont` — -20); элемент стиля конфигурации
/// номера в замере не имеет и не пишется.
struct FormFontSpec {
    /// `style:Имя` для шрифта-элемента стиля; пусто у собственного шрифта.
    std::u16string styleRef;
    /// `faceName` собственного шрифта.
    std::u16string faceName;
    /// Кегль в десятых пункта (120 — 12 pt); 0 — не задан.
    int heightTenths = 0;
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool strikeout = false;
    /// Начертания заданы явно: у ссылки на элемент стиля тогда пишется и
    /// значение `false` — оно снимает начертание стиля.
    bool hasFlags = false;
    /// Масштаб в процентах; 100 — умолчание платформы.
    int scale = 100;
    /// Писать ли шрифт: без флага запись и узел расположения не трогаются.
    bool write = false;
};

struct FormItemUpdate {
    std::u16string catalog;
    std::u16string form;
    std::u16string name;

    bool updateTitle = false;
    std::u16string title;
    bool updateTooltip = false;
    std::u16string tooltip;
    bool updateVisible = false;
    bool visible = true;
    bool updateEnabled = false;
    bool enabled = true;
    bool updateReadOnly = false;
    bool readOnly = false;
    bool updateMultiLine = false;
    bool multiLine = false;
    bool updateShowTitle = false;
    bool showTitle = true;
    bool updateTitleLocation = false;
    int titleLocation = 1;
    bool updateOrientation = false;
    int orientation = 1;
    bool updateRepresentation = false;
    int representation = 0;
    bool updateBehavior = false;
    int behavior = 0;
    bool updateCollapsed = false;
    bool collapsed = false;
    /// Отступы внутри группы: 0 — не задано, 1 — нет, 2 — половина,
    /// 3 — одинарный, 4 — полтора, 5 — двойной (ADR-0185).
    bool updateHorizontalSpacing = false;
    int horizontalSpacing = 0;
    bool updateVerticalSpacing = false;
    int verticalSpacing = 0;
    /// Выравнивание содержимого группы: 0 — левое/верх, 1 — центр,
    /// 2 — правое/низ, 3 — не задано.
    bool updateHorizontalAlign = false;
    int horizontalAlign = 0;
    bool updateVerticalAlign = false;
    int verticalAlign = 0;
    /// Положение группы в родителе: 0 — левое/верх, 1 — центр,
    /// 2 — правое/низ, 3 — не задано.
    bool updateGroupHorizontalAlign = false;
    int groupHorizontalAlign = 2;
    bool updateGroupVerticalAlign = false;
    int groupVerticalAlign = 0;
    /// «Через интервал»: 0 — использовать, 1 — не использовать, 2 — не задано.
    bool updateThroughAlign = false;
    int throughAlign = 0;
    bool updateShowLeftMargin = false;
    bool showLeftMargin = true;
    /// Ширина колонок: 0 — не задано, 1 — одинаковая, 2 — левая широкая,
    /// 3 — левая самая широкая, 4 — левая узкая, 5 — левая самая узкая.
    bool updateChildItemsWidth = false;
    int childItemsWidth = 0;
    /// Выравнивание детей: 1 — нет, 2 — элементы слева, заголовки слева,
    /// 3 — элементы справа, заголовки слева, 5 — элементы и заголовки справа,
    /// 6 — заголовки слева, данные автоматически.
    bool updateChildrenAlign = false;
    int childrenAlign = 1;
    /// Представление управления: 1 — картинка.
    bool updateControlRepresentation = false;
    int controlRepresentation = 0;
    /// Растяжение группы: 0 — нет, 1 — да, 2 — не задано.
    bool updateStretch = false;
    int horizontalStretch = 2;
    int verticalStretch = 2;
    /// Представление подсказки: 0 — не задано, 1 — нет, 2 — всплывающая,
    /// 3 — кнопкой, 5 — сверху, 6 — слева, 7 — снизу, 8 — справа.
    bool updateToolTipRepresentation = false;
    int toolTipRepresentation = 0;
    /// Цвета группы: `#RRGGBB` или `auto`.
    bool updateBackColor = false;
    std::u16string backColor;
    bool updateTitleTextColor = false;
    std::u16string titleTextColor;
    bool updateCollapsedTitle = false;
    std::u16string collapsedTitle;
    bool updateColumnsCount = false;
    int columnsCount = 0;
    bool updateWidth = false;
    int width = -1;
    bool updateHeight = false;
    int height = -1;
    /// Шрифт заголовка группы (ADR-0186): `{7, …}` в записи элемента.
    FormFontSpec titleFont;
    /// Шрифт элемента `<Font>` (ADR-0187, ADR-0188): у поля — узел
    /// расположения, место зависит от вида (ввод — 40, надпись — 10,
    /// флажок — 7, картинка — 12, календарь — 10), у кнопки — двадцать
    /// второе поле записи, у надписи — пятнадцатое.
    FormFontSpec font;
    /// Сочетание клавиш (`Ctrl+Shift+F5`, `F5`, `Esc`); пустая строка снимает
    /// значение, как и на платформе.  Положение 18 записи — ADR-0186.
    bool updateShortcut = false;
    std::u16string shortcut;
    /// Формат: локализованный текст в поле 6 узла расположения; пусто снимает.
    bool updateFormat = false;
    std::u16string format;
    /// Текущая строка: 0 — Use, 1 — DontUse, 2 — Auto (умолчание платформы);
    /// поле 25 узла расположения.
    bool updateCurrentRowUse = false;
    int currentRowUse = 2;
    /// Путь к данным заголовка (`Объект.Наименование`): поле 5 узла
    /// расположения; пусто снимает значение.
    bool updateTitleDataPath = false;
    std::u16string titleDataPath;
    /// Представление закладок группы страниц (вид 3): 0 — None, 1 — TabsOnTop,
    /// 2 — TabsOnBottom.  Пишется в блок `{4,…}` поля 20 — замер ADR-0189.
    bool updatePagesRepresentation = false;
    int pagesRepresentation = 1;
    /// Отображение группы кнопок (вид 6): 0 — Auto, 2 — Compact.  Блок `{2,…}`
    /// поля 20 — замер ADR-0189.
    bool updateButtonGroupRepresentation = false;
    int buttonGroupRepresentation = 0;
    /// Источник команд группы кнопок (`<CommandSource>`, ADR-0190): пусто —
    /// свойство снимается, `Form` — команды формы,
    /// `FormCommandPanelGlobalCommands` — глобальные команды командной панели,
    /// `Item.<имя>` — команды элемента формы (таблицы).  Первое поле блока
    /// `{2,…}` поля 20 — ссылка `{номер, GUID коллекции}`.
    bool updateCommandSource = false;
    std::u16string commandSource;
    /// Обработчики событий элемента (замер ADR-0191): `set` ставит или
    /// заменяет обработчик по имени события, `remove` снимает, `clear` снимает
    /// все.  Запись набора раскладывается по двум местам, как у платформы:
    /// `OnChange` — в поле 40 узла элемента, остальные события — в запись узла
    /// расположения (замер ADR-0192).  У вида элемента, для которого GUID-ы
    /// событий не измерены (кнопки, обычные группы, страницы), правка
    /// отклоняется, а не пишется наугад.
    v8::metadata::FormEventEdit events;
    /// Дописать в модуль формы заготовки процедур для поставленных событий
    /// (ADR-0193); у вида элемента, для которого директива обработчика не
    /// измерена, правка отклоняется целиком.
    bool createHandlers = true;
};

bool updateFormItem(v8::storage::DatabaseEditor& editor, const FormItemUpdate& draft,
                    FormWriteResult* result, std::u16string* error);


/// Правка обработчиков событий самой формы (`<Events>` рядом с
/// `<AutoCommandBar>`): `set` ставит или заменяет, `remove` снимает по имени,
/// `clear` снимает все.  Запись ищется среди полей заголовка формы по форме
/// `{n,(GUID,"процедура")×n,1,0,…}` и заменяется целиком; у форм документов
/// `BeforeWrite`/`BeforeWriteAtServer` пишутся платформенными GUID-ами
/// варианта документа (замер ADR-0191, ADR-0192).
struct FormEventsUpdate {
    std::u16string catalog;
    std::u16string form;
    v8::metadata::FormEventEdit events;
    /// Дописать заготовки процедур-обработчиков в модуль формы — так делает
    /// Конфигуратор при выборе события (ADR-0193).  Выключение оставляет
    /// модуль как есть: процедуру пишет пользователь.
    bool createHandlers = true;
};

bool updateFormEvents(v8::storage::DatabaseEditor& editor,
                      const FormEventsUpdate& draft, FormWriteResult* result,
                      std::u16string* error);


/// Правка свойств заголовка формы в двоичной записи (`form set-header-db`):
/// заголовок (десятое поле заголовка, локализованная строка), автозаголовок
/// (девятое поле, 0/1), положение командной панели (семнадцатое, 0 — нет,
/// 1 — авто, 2 — сверху, 3 — снизу) и вертикальная прокрутка (пятьдесят пятое,
/// 0 — авто, 1 — использовать, 2 — при необходимости, 3 — без растягивания) —
/// замер ADR-0197 на платформе 8.3.27.  Заголовок короче нужного поля
/// отклоняется: у выгруженных форм он длиннее пятидесяти пяти полей, а
/// дописывать недостающие поля догадкой нельзя.  Исключение — прокрутка со
/// значением «авто»: отсутствующее поле 55 и так означает «авто», поэтому
/// такая правка ничего не пишет (так правятся формы, созданные шаблоном
/// `addEmptyForm` с заголовком из 52 полей).
struct FormHeaderUpdate {
    std::u16string catalog;
    std::u16string form;
    bool updateTitle = false;
    /// Пустая строка снимает собственный заголовок — платформа пишет `{1,0}`.
    std::u16string title;
    bool updateAutoTitle = false;
    bool autoTitle = true;
    bool updateCommandBarLocation = false;
    int commandBarLocation = 1;
    bool updateVerticalScroll = false;
    /// Номера значений — как у `v8::form::scrollPolicyCode`.
    int verticalScroll = 0;
};

bool updateFormHeader(v8::storage::DatabaseEditor& editor,
                      const FormHeaderUpdate& draft, FormWriteResult* result,
                      std::u16string* error);


/// Модуль формы в двоичной записи: текст лежит третьим элементом корня, после
/// заголовка, и совпадает с `Ext/Form/Module.bsl` XML-выгрузки символ в символ
/// (BOM в файле выгрузки — не часть текста; строки — CRLF, замер ADR-0193).
struct FormModuleInfo {
    std::u16string uuid;
    std::u16string text;
    /// Модуль объявлен (у формы без модуля третий элемент — пустая строка).
    bool present = false;
};

/// Читает модуль формы из базы: из `CONFIGSAVE`, если в базе есть неприменённая
/// конфигурация, иначе из `CONFIG`.
bool readFormModule(const std::filesystem::path& databasePath, std::u16string_view owner,
                    std::u16string_view form, FormModuleInfo* info,
                    std::u16string* error);

/// Текст двоичной записи формы из базы (`<uuid>.0`) как есть — та же запись,
/// что разбирает `v8::form::parseForm`.  Нужен для замеров двоичного формата:
/// поля, которых нет в разобранной модели (тип реквизита, служебные узлы),
/// видны только в тексте (замер ADR-0206).
bool readFormPayloadText(const std::filesystem::path& databasePath, std::u16string_view owner,
                         std::u16string_view form, std::u16string* text,
                         std::u16string* uuid, std::u16string* error);

/// Replaces the whole binary record of a form with a snapshot obtained from
/// `readFormPayloadText` (undo/redo of changes made in FormView).  The text is
/// parsed and passed through the regular staged-configuration writer, so the
/// usual apply/save step and `versions` update are preserved.  Only the form
/// payload changes; other forms, modules and object descriptors stay as they
/// are in the database.
bool replaceFormPayloadText(v8::storage::DatabaseEditor& editor,
                            std::u16string_view owner, std::u16string_view form,
                            std::u16string_view text, FormWriteResult* result,
                            std::u16string* error);

/// Записывает модуль формы в staged-конфигурацию (`CONFIGSAVE`): текст кладётся
/// третьим элементом корня формы.  Пустой текст допустим — это модуль без кода.
/// Применение — платформой (`/UpdateDBCfg`) или `applyStagedConfiguration`.
/// Синтаксис BSL проверяет вызывающая сторона: библиотека не знает про `bsl`.
bool updateFormModule(v8::storage::DatabaseEditor& editor, std::u16string_view owner,
                      std::u16string_view form, std::u16string_view text,
                      FormWriteResult* result, std::u16string* error);


/// Создание обычной группы в форме без Конфигуратора.  Запись группы — шаблон,
/// снятый с платформы 8.3.27 (ADR-0183): «Основная» для этого не клонируется,
/// поэтому вид, дети и подсказка контейнера писцу безразличны.  Свойства группы
/// лежат в узле расположения (поле 20) и пишутся по замеру
/// [0184](0184-form-group-properties.md).
struct FormGroupDraft {
    std::u16string catalog;
    std::u16string form;
    std::u16string name;
    std::u16string title;
    /// Ориентация: 0 — вертикальная, 1 — горизонтальная, 2 — всегда
    /// горизонтальная, 3 — горизонтальная «если помещается» (платформенное
    /// умолчание для `<UsualGroup>` без `<Group>`).  Умолчание письма —
    /// вертикальная, как у группы, созданной в Конфигураторе.
    int orientation = 0;
    /// Поведение: 0 — обычное, 1 — сворачиваемое, 2 — всплывающее;
    /// -1 — не писать (в записи остаётся платформенная пометка «не задано»).
    int behavior = -1;
    /// Представление: 0 — нет, 1 — сильное разделение, 2 — слабое,
    /// 3 — обычное; -1 — не писать (в записи остаётся `2`, умолчание
    /// платформы — слабое разделение).
    int representation = -1;
    /// Показ заголовка: 1 — показывать, 0 — скрыть; -1 — не писать.
    int showTitle = -1;
    /// Группа свёрнута при открытии формы: 1/0; -1 — не писать.  Допустимо
    /// только со сворачиваемым поведением.
    int collapsed = -1;
    /// Отступы внутри группы: 0 — не задано, 1 — нет, 2 — половина,
    /// 3 — одинарный, 4 — полтора, 5 — двойной; -1 — не писать (ADR-0185).
    int horizontalSpacing = -1;
    int verticalSpacing = -1;
    /// Выравнивание содержимого: 0 — левое/верх, 1 — центр, 2 — правое/низ,
    /// 3 — не задано; -1 — не писать.
    int horizontalAlign = -1;
    int verticalAlign = -1;
    /// «Через интервал»: 0 — использовать, 1 — не использовать, 2 — не
    /// задано; -1 — не писать.
    int throughAlign = -1;
    /// Левое поле группы: 1 — показано (умолчание), 0 — скрыто; -1 — не писать.
    int showLeftMargin = -1;
    /// Ширина колонок: 0 — не задано, 1 — одинаковая, 2 — левая широкая,
    /// 3 — левая самая широкая, 4 — левая узкая, 5 — левая самая узкая.
    int childItemsWidth = -1;
    /// Выравнивание детей: 1 — нет (умолчание), 2 — элементы слева, заголовки
    /// слева, 3 — элементы справа, заголовки слева, 5 — элементы и заголовки
    /// справа, 6 — заголовки слева, данные автоматически; -1 — не писать.
    int childrenAlign = -1;
    /// Представление управления: 1 — картинка (платформа принимает для группы
    /// только `Picture`); -1 — не писать.
    int controlRepresentation = -1;
    /// Представление подсказки: 0 — не задано, 1 — нет, 2 — всплывающая,
    /// 3 — кнопкой, 5 — сверху, 6 — слева, 7 — снизу, 8 — справа; -1 — не
    /// писать.
    int toolTipRepresentation = -1;
    /// Фон группы и цвет текста заголовка: `#RRGGBB` или `auto` (снять
    /// значение).  Пустая строка при поднятом флаге — то же, что `auto`.
    bool writeBackColor = false;
    std::u16string backColor;
    bool writeTitleTextColor = false;
    std::u16string titleTextColor;
    /// Заголовок свёрнутой группы; пишется при поднятом флаге.
    bool writeCollapsedTitle = false;
    std::u16string collapsedTitle;
    /// Ширина и высота группы в единицах формы: 0 — авто; -1 — не писать.
    int width = -1;
    int height = -1;
    /// Растяжение: 0 — нет, 1 — да, 2 — не задано; -1 — не писать.
    int horizontalStretch = -1;
    int verticalStretch = -1;
    /// Положение группы в родителе: 0 — левое/верх, 1 — центр, 2 — правое/низ,
    /// 3 — не задано; -1 — не писать.
    int groupHorizontalAlign = -1;
    int groupVerticalAlign = -1;
    /// Доступность и «только чтение»: 1/0; -1 — не писать (умолчания
    /// платформы — доступна и не «только чтение»).
    int enabled = -1;
    int readOnly = -1;
    /// Шрифт заголовка группы (ADR-0186): `{7, …}` в записи элемента.
    FormFontSpec titleFont;
    /// Сочетание клавиш: положение 18 записи; пустая строка — снять.
    bool writeShortcut = false;
    std::u16string shortcut;
    /// Формат (поле 6 узла расположения): локализованный текст.
    bool writeFormat = false;
    std::u16string format;
    /// Текущая строка (поле 25 узла расположения): 0 — Use, 1 — DontUse,
    /// 2 — Auto; -1 — не писать.
    int currentRowUse = -1;
    /// Путь к данным заголовка (поле 5 узла расположения).
    bool writeTitleDataPath = false;
    std::u16string titleDataPath;
};

bool addFormGroup(v8::storage::DatabaseEditor& editor, const FormGroupDraft& draft,
                  FormWriteResult* result, std::u16string* error);

/// Переименование группы формы и, при необходимости, её заголовка.
struct FormGroupUpdate {
    std::u16string catalog;
    std::u16string form;
    std::u16string name;
    std::u16string newName;
    std::u16string title;
};

bool updateFormGroup(v8::storage::DatabaseEditor& editor, const FormGroupUpdate& draft,
                     FormWriteResult* result, std::u16string* error);

/// Удаление пустой пользовательской группы формы.
struct FormGroupDelete {
    std::u16string catalog;
    std::u16string form;
    std::u16string name;
};

bool removeFormGroup(v8::storage::DatabaseEditor& editor, const FormGroupDelete& draft,
                     FormWriteResult* result, std::u16string* error);


/// Перенос поля ввода в группу или на страницу формы.  И поле, и приёмник
/// ищутся по всему дереву: поле обычно лежит в «Основной», а страница — внутри
/// группы страниц.  Приёмником может быть обычная группа (вид 5) или страница
/// (вид 4); группа страниц, группа кнопок и панель отклоняются.
struct FormFieldGroupMove {
    std::u16string catalog;
    std::u16string form;
    std::u16string field;
    /// Имя группы или страницы; пусто — перенос отклоняется.
    std::u16string group;
};

bool moveFormFieldToGroup(v8::storage::DatabaseEditor& editor, const FormFieldGroupMove& draft,
                          FormWriteResult* result, std::u16string* error);

/// Возврат поля из пользовательской группы или страницы на верхний уровень
/// формы.  Поле ищется по всему дереву, поэтому убрать со страницы можно той же
/// командой; на верхний уровень пара «UUID класса, элемент» дописывается
/// последней (замер: у полей верхнего уровня UUID класса 77ffcc29).
struct FormFieldGroupOut {
    std::u16string catalog;
    std::u16string form;
    std::u16string field;
    /// Группа или страница, в которой должно лежать поле; пусто — не проверять.
    std::u16string group;
};

bool moveFormFieldOutOfGroup(v8::storage::DatabaseEditor& editor,
                             const FormFieldGroupOut& draft, FormWriteResult* result,
                             std::u16string* error);

/// Перестановка поля внутри пользовательской группы или страницы формы.
/// Группа ищется по всему дереву; местами меняются пары «UUID класса, элемент»,
/// поэтому надписи и прочие соседи перестановку переживают.
struct FormFieldGroupReorder {
    std::u16string catalog;
    std::u16string form;
    std::u16string group;
    std::u16string field;
    int offset = 0;
};

bool moveFormFieldInGroup(v8::storage::DatabaseEditor& editor,
                          const FormFieldGroupReorder& draft, FormWriteResult* result,
                          std::u16string* error);


/// Кнопка командной панели с командой формы.  И команда, и кнопка создаются
/// в бинарном payload по замеру платформы 8.3.27 (ADR-0177).
struct FormButtonDraft {
    /// Владелец формы: справочник, «Документ.Имя» или просто имя документа.
    std::u16string catalog;
    std::u16string form;
    /// Имя кнопки; оно же основа имени команды и подсказки.
    std::u16string name;
    /// Заголовок кнопки (заголовок команды); пусто — имя.
    std::u16string title;
    /// Имя команды формы; пусто — <имя>Команда.
    std::u16string command;
    /// Имя обработчика команды; пусто — имя команды.
    std::u16string action;
    /// Дописать заготовку `&НаКлиенте Процедура <действие>(Команда)` в модуль
    /// формы — как Конфигуратор при создании команды (замер ADR-0193: 15 042
    /// из 15 307 обработчиков команд в корпусе).  Выключается `--no-handlers`.
    bool createHandlers = true;
    /// Группа, страница или группа кнопок, в которую положить кнопку; пусто —
    /// командная панель формы.
    std::u16string group;
};

/// Добавляет кнопку в командную панель формы (или в выбранный контейнер) и
/// команду в раздел команд.  Заголовок кнопки берётся из команды; при первой
/// кнопке форма получает запись интерфейса, которую пишет платформа.
bool addFormButton(v8::storage::DatabaseEditor& editor, const FormButtonDraft& draft,
                   FormWriteResult* result, std::u16string* error);


/// Надпись (декорация) в форме без Конфигуратора.  Запись снята с формы
/// 8.3.27: код элемента 12, имя — седьмое поле, заголовок — восьмое,
/// служебное контекстное меню и подсказка — вложенные узлы (ADR-0179).
struct FormDecorationDraft {
    std::u16string catalog;
    std::u16string form;
    /// Имя надписи; оно же основа имён контекстного меню и подсказки.
    std::u16string name;
    /// Текст надписи; пусто — имя.
    std::u16string title;
    /// Группа или страница, в которую положить надпись; пусто — верхний
    /// уровень формы.
    std::u16string group;
};

/// Добавляет надпись в конец выбранного контейнера формы.  Ссылка на элемент
/// коллекции получает UUID класса декораций, как пишет платформа.
bool addFormDecoration(v8::storage::DatabaseEditor& editor, const FormDecorationDraft& draft,
                       FormWriteResult* result, std::u16string* error);


/// Группа страниц в форме без Конфигуратора.  Запись снята с формы 8.3.27:
/// код элемента 22, вид группы 3, поле 20 — блок закладок (ADR-0180).
struct FormPagesDraft {
    std::u16string catalog;
    std::u16string form;
    /// Имя группы страниц; оно же основа имени подсказки.
    std::u16string name;
    /// Заголовок группы страниц; пусто — без заголовка.
    std::u16string title;
    /// Обычная группа или страница, в которую положить страницы; пусто —
    /// верхний уровень формы.
    std::u16string group;
};

/// Добавляет пустую группу страниц (закладки сверху) в конец выбранного
/// контейнера формы.  Страницы в группу добавляет `addFormPage`.
bool addFormPages(v8::storage::DatabaseEditor& editor, const FormPagesDraft& draft,
                  FormWriteResult* result, std::u16string* error);


/// Страница внутри группы страниц.
struct FormPageDraft {
    std::u16string catalog;
    std::u16string form;
    /// Имя группы страниц, в которую добавить страницу.
    std::u16string pages;
    /// Имя страницы; оно же основа имени подсказки.
    std::u16string name;
    /// Заголовок на закладке; пусто — без заголовка.
    std::u16string title;
};

/// Добавляет страницу в конец группы страниц; повторы имён элементов формы и
/// чужие контейнеры отклоняются.
bool addFormPage(v8::storage::DatabaseEditor& editor, const FormPageDraft& draft,
                 FormWriteResult* result, std::u16string* error);


/// Удаление элемента формы (поля, группы, кнопки, декорации, подменю).
struct FormItemDelete {
    std::u16string catalog;
    std::u16string form;
    std::u16string name;
};

/// Удаляет элемент и его служебный UUID из коллекции контейнера и уменьшает
/// счётчик элементов.  Команда формы, связанная с кнопкой, не удаляется.
bool removeFormItem(v8::storage::DatabaseEditor& editor, const FormItemDelete& draft,
                    FormWriteResult* result, std::u16string* error);


/// Перестановка элемента формы внутри его контейнера.
struct FormItemMove {
    std::u16string catalog;
    std::u16string form;
    std::u16string name;
    /// -1 — выше, +1 — ниже.
    int offset = -1;
};

bool moveFormItem(v8::storage::DatabaseEditor& editor, const FormItemMove& draft,
                  FormWriteResult* result, std::u16string* error);

} // namespace v8::metadata
