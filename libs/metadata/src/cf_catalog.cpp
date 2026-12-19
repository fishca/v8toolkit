#include "v8/metadata/cf_catalog.h"

#include <initializer_list>
#include <iterator>
#include <map>
#include <utility>

namespace v8::metadata::cf {
namespace {

// GUID of the «Общие модули» collection.  It is the only kind whose double
// click opens the module text: the module is the object's whole content
// (ADR-0017).  Both the category table and the module-slot table use it.
constexpr char16_t kCommonModulesGuid[] = u"0fe48980-252d-11d6-a3c7-0050bae0a776";

struct CategoryDefinition {
    const char16_t* guid;
    const char16_t* title;
    const char16_t* typeTitle;
};

// GUIDs of the root metadata collections of 1C:8.  Verified against the
// configuration root text of 8.2, 8.3 and 8.3.16+ files.
const CategoryDefinition kCategoryDefinitions[] = {
    {u"0195e80c-b157-11d4-9435-004095e12fc7", u"Константы", u"Константа"},
    {u"cf4abea6-37b2-11d4-940f-008048da11f9", u"Справочники", u"Справочник"},
    {u"061d872a-5787-460e-95ac-ed74ea3a3e84", u"Документы", u"Документ"},
    {u"36a8e346-9aaa-4af9-bdbd-83be3c177977", u"Нумераторы", u"Нумератор"},
    {u"4612bd75-71b7-4a5c-8cc5-2b0b65f9fa0d", u"Журналы документов", u"Журнал документов"},
    {u"f6a80749-5ad7-400b-8519-39dc5dff2542", u"Перечисления", u"Перечисление"},
    {u"631b75a0-29e2-11d6-a3c7-0050bae0a776", u"Отчеты", u"Отчет"},
    {u"bf845118-327b-4682-b5c6-285d2a0eb296", u"Обработки", u"Обработка"},
    {u"857c4a91-e5f4-4fac-86ec-787626f1c108", u"Планы обмена", u"План обмена"},
    {u"238e7e88-3c5f-48b2-8a3b-81ebbecb20ed", u"Планы счетов", u"План счетов"},
    {u"82a1b659-b220-4d94-a9bd-14d757b95a48", u"Планы видов характеристик",
     u"План видов характеристик"},
    {u"30b100d6-b29f-47ac-aec7-cb8ca8a54767", u"Планы видов расчета", u"План видов расчета"},
    {u"13134201-f60b-11d5-a3c7-0050bae0a776", u"Регистры сведений", u"Регистр сведений"},
    {u"b64d9a40-1642-11d6-a3c7-0050bae0a776", u"Регистры накопления", u"Регистр накопления"},
    {u"2deed9b8-0056-4ffe-a473-c20a6c32a0bc", u"Регистры бухгалтерии", u"Регистр бухгалтерии"},
    {u"f2de87a8-64e5-45eb-a22d-b3aedab050e7", u"Регистры расчета", u"Регистр расчета"},
    {u"bc587f20-35d9-11d6-a3c7-0050bae0a776", u"Последовательности", u"Последовательность"},
    {u"fcd3404e-1523-48ce-9bc0-ecdb822684a1", u"Бизнес-процессы", u"Бизнес-процесс"},
    {u"3e63355c-1378-4953-be9b-1deb5fb6bec5", u"Задачи", u"Задача"},
    {u"5274d9fc-9c3a-4a71-8f5e-a0db8ab23de5", u"Внешние источники данных",
     u"Внешний источник данных"},

    {kCommonModulesGuid, u"Общие модули", u"Общий модуль"},
    {u"07ee8426-87f1-11d5-b99c-0050bae0a95d", u"Общие формы", u"Общая форма"},
    {u"0c89c792-16c3-11d5-b96b-0050bae0a95d", u"Общие макеты", u"Общий макет"},
    {u"7dcd43d9-aca5-4926-b549-1842e6a4e8cf", u"Общие картинки", u"Общая картинка"},
    {u"2f1a5187-fb0e-4b05-9489-dc5dd6412348", u"Общие команды", u"Общая команда"},
    {u"1c57eabe-7349-44b3-b1de-ebfeab67b47d", u"Группы команд", u"Группа команд"},
    {u"15794563-ccec-41f6-a83c-ec5f7b9a5bc1", u"Общие реквизиты", u"Общий реквизит"},
    {u"09736b02-9cac-4e3f-b4f7-d3e9576ab948", u"Роли", u"Роль"},
    {u"37f2fa9a-b276-11d4-9435-004095e12fc7", u"Подсистемы", u"Подсистема"},
    {u"24c43748-c938-45d0-8d14-01424a72b11e", u"Параметры сеанса", u"Параметр сеанса"},
    {u"af547940-3268-434f-a3e7-e47d6d2638c3", u"Функциональные опции", u"Функциональная опция"},
    {u"30d554db-541e-4f62-8970-a1c6dcfeb2bc", u"Параметры функциональных опций",
     u"Параметр функциональной опции"},
    {u"c045099e-13b9-4fb6-9d50-fca00202971e", u"Определяемые типы", u"Определяемый тип"},
    {u"3e7bfcc0-067d-11d6-a3c7-0050bae0a776", u"Критерии отбора", u"Критерий отбора"},
    {u"4e828da6-0f44-4b5b-b1c0-a2b3cfe7bdcc", u"Подписки на события", u"Подписка на событие"},
    {u"11bdaf85-d5ad-4d91-bb24-aa0eee139052", u"Регламентные задания", u"Регламентное задание"},
    {u"46b4cd97-fd13-4eaa-aba2-3bddd7699218", u"Хранилища настроек", u"Хранилище настроек"},
    {u"3e5404af-6ef8-4c73-ad11-91bd2dfac4c8", u"Стили", u"Стиль"},
    {u"58848766-36ea-4076-8800-e91eb49590d7", u"Элементы стиля", u"Элемент стиля"},
    {u"9cd510ce-abfc-11d4-9434-004095e12fc7", u"Языки", u"Язык"},
    {u"39bddf6a-0c3c-452b-921c-d99cfa1c2f1b", u"Интерфейсы", u"Интерфейс"},
    {u"0fffc09c-8f4c-47cc-b41c-8d5c5a221d79", u"HTTP-сервисы", u"HTTP-сервис"},
    {u"8657032e-7740-4e1d-a3ba-5dd6e8afb78f", u"Web-сервисы", u"Web-сервис"},
    {u"d26096fb-7a5d-4df9-af63-47d04771fa9b", u"WS-ссылки", u"WS-ссылка"},
    {u"cc9df798-7c94-4616-97d2-7aa0b7bc515e", u"XDTO-пакеты", u"XDTO-пакет"},
    {u"6e6dc072-b7ac-41e7-8f88-278d25b6da2a", u"Боты", u"Бот"},
    {u"a7641777-7813-45c6-96ef-9d51587a6ac6", u"WebSocket-клиенты", u"WebSocket-клиент"},
    {u"bf3420b0-f6f9-41a0-b83a-fe9d4ab0b65d", u"Сервисы интеграции", u"Сервис интеграции"},
};

struct TableGuidDefinition {
    const char16_t* guid;
    SectionKind kind;
};

// GUIDs of composition tables found in object texts.  Some are common to all
// kinds, some depend on the object kind and on the format version.
const TableGuidDefinition kSectionTableGuids[] = {
    // Common.
    {u"3daea016-69b7-4ed4-9453-127911372fe6", SectionKind::Templates},

    // Exchange plans: own tables for attributes, tabular sections and forms.
    {u"1a1b4fea-e093-470d-94ff-1d2f16cda2ab", SectionKind::Attributes},
    {u"52293f4b-f98c-43ea-a80f-41047ae7ab58", SectionKind::TabularSections},
    {u"87c509ab-3d38-4d67-b379-aca796298578", SectionKind::Forms},

    // Catalogs (and related objects in format 1.5).
    {u"4fe87c89-9ad4-43f6-9fdb-9dc83b3879c6", SectionKind::Commands},
    {u"932159f9-95b2-4e76-a8dd-8849fe5c5ded", SectionKind::TabularSections},
    {u"cf4abea7-37b2-11d4-940f-008048da11f9", SectionKind::Attributes},
    {u"fdf816d2-1ead-11d5-b975-0050bae0a95d", SectionKind::Forms},
    {u"888744e1-b616-11d4-9436-004095e12fc7", SectionKind::TabularAttributes},

    // Universal format 1.5 tables (external processing and similar).  В этом
    // формате таблица реквизитов табличной части — не `888744e1`, а
    // `5d24a9d1`: она вложена в элемент ТЧ третьим членом, рядом с записью
    // свойств `{11,…}`.  Без её GUID колонки ТЧ не читались ни у одной
    // обработки УТ 11.5 (ADR-0229).
    {u"2bcef0d1-0981-11d6-b9b8-0050bae0a95d", SectionKind::TabularSections},
    {u"d5b0e5ed-256d-401c-9c36-f630cafd8a62", SectionKind::Forms},
    {u"ec6bb5e5-b7a8-4d75-bec9-658107a699cf", SectionKind::Attributes},
    {u"45556acb-826a-4f73-898a-6025fc9536e1", SectionKind::Commands},
    {u"5d24a9d1-098e-11d6-b9b8-0050bae0a95d", SectionKind::TabularAttributes},

    // Reports (format 8.3): таблицы лежат в корне записи объекта GUID-ами вида
    // `*-29e2-11d6-a3c7-0050bae0a776`.  Реквизиты табличной части вложены в
    // элемент ТЧ так же, как у документов, но своей таблицей — `c339c860`.
    // Замер: отчёт «НаличиеСчетовФактур» УТ 11.5.22, ТЧ «ДополнительныеПоля»
    // (`{0,{11,…}},"1",{c339c860…,2,…}`, ADR-0229).
    {u"7e7123e0-29e2-11d6-a3c7-0050bae0a776", SectionKind::Attributes},
    {u"a3b368c0-29e2-11d6-a3c7-0050bae0a776", SectionKind::Forms},
    {u"b077d780-29e2-11d6-a3c7-0050bae0a776", SectionKind::TabularSections},
    {u"c339c860-29e2-11d6-a3c7-0050bae0a776", SectionKind::TabularAttributes},

    // Documents (format 1.6).
    {u"21c53e09-8950-4b5e-a6a0-1054f1bbc274", SectionKind::TabularSections},
    {u"45e46cbc-3e24-4165-8b7b-cc98a6f80211", SectionKind::Attributes},
    {u"fb880e93-47d7-4127-9357-a20e69c17545", SectionKind::Forms},
    {u"b544fc6a-2ba3-4885-8fb2-cb289fb6d65e", SectionKind::Commands},
    {u"a49a35ce-120a-4c80-8eea-b0618479cd70", SectionKind::Commands},

    // Other command tables (known 1C GUIDs).
    {u"f27c2152-a2c9-4c30-adb1-130f5eb2590f", SectionKind::Commands},
    {u"7a3e533c-f232-40d5-a932-6a311d2480bf", SectionKind::Commands},
    {u"b44ba719-945c-445c-8aab-1088fa4df16e", SectionKind::Commands},
    {u"7162da60-f7fe-4d78-ad5d-e31700f9af18", SectionKind::Commands},
    {u"d5207c64-11d5-4d46-bba2-55b7b07ff4eb", SectionKind::Commands},
    {u"0df30176-6865-4787-9fc8-609eb144174f", SectionKind::Commands},
    {u"99f328af-a77f-4572-a2d8-80ed20c81890", SectionKind::Commands},

    // Selection criteria: forms and commands.
    {u"00867c40-06b1-11d6-a3c7-0050bae0a776", SectionKind::Forms},
    {u"23fa3b84-220a-40e9-8331-e588bed87f7d", SectionKind::Commands},

    // Settings storages: forms.
    {u"b8533c0c-2342-4db3-91a2-c2b08cbf6b23", SectionKind::Forms},
};

char16_t toLowerAscii(char16_t ch) {
    return (ch >= u'A' && ch <= u'Z') ? static_cast<char16_t>(ch - u'A' + u'a') : ch;
}

bool equalsIgnoreCase(std::u16string_view left, std::u16string_view right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (toLowerAscii(left[i]) != toLowerAscii(right[i])) {
            return false;
        }
    }
    return true;
}

std::u16string lowerCase(std::u16string_view text) {
    std::u16string result(text);
    for (char16_t& ch : result) {
        ch = toLowerAscii(ch);
    }
    return result;
}

const std::map<std::u16string, std::vector<SectionLayout>>& layouts() {
    static const std::map<std::u16string, std::vector<SectionLayout>> result = [] {
        std::map<std::u16string, std::vector<SectionLayout>> map;
        const auto add = [&map](const char16_t* categoryGuid,
                                std::initializer_list<SectionLayout> sections) {
            map.emplace(lowerCase(categoryGuid), std::vector<SectionLayout>(sections));
        };

        // Catalogs: templates 3, commands 4, tabular sections 5, attributes 6,
        // forms 7.
        add(u"cf4abea6-37b2-11d4-940f-008048da11f9", {{SectionKind::Templates, 3},
                                                      {SectionKind::Commands, 4},
                                                      {SectionKind::TabularSections, 5},
                                                      {SectionKind::Attributes, 6},
                                                      {SectionKind::Forms, 7}});

        // Documents: tabular sections 3, templates 4, attributes 5,
        // commands 6, forms 7.
        add(u"061d872a-5787-460e-95ac-ed74ea3a3e84", {{SectionKind::TabularSections, 3},
                                                      {SectionKind::Templates, 4},
                                                      {SectionKind::Attributes, 5},
                                                      {SectionKind::Commands, 6},
                                                      {SectionKind::Forms, 7}});

        // Document journals: templates 3, columns 4, commands 5, forms 6.
        add(u"4612bd75-71b7-4a5c-8cc5-2b0b65f9fa0d", {{SectionKind::Templates, 3},
                                                      {SectionKind::JournalColumns, 4},
                                                      {SectionKind::Commands, 5},
                                                      {SectionKind::Forms, 6}});

        // Enums: forms 3, templates 4, commands 5, values 6.
        add(u"f6a80749-5ad7-400b-8519-39dc5dff2542", {{SectionKind::Forms, 3},
                                                      {SectionKind::Templates, 4},
                                                      {SectionKind::Commands, 5},
                                                      {SectionKind::Values, 6}});

        // Reports: templates 3, attributes 4, forms 5, tabular sections 6,
        // commands 7.
        add(u"631b75a0-29e2-11d6-a3c7-0050bae0a776", {{SectionKind::Templates, 3},
                                                      {SectionKind::Attributes, 4},
                                                      {SectionKind::Forms, 5},
                                                      {SectionKind::TabularSections, 6},
                                                      {SectionKind::Commands, 7}});

        // Data processors: tabular sections 3, templates 4, commands 5,
        // forms 6, attributes 7.
        add(u"bf845118-327b-4682-b5c6-285d2a0eb296", {{SectionKind::TabularSections, 3},
                                                      {SectionKind::Templates, 4},
                                                      {SectionKind::Commands, 5},
                                                      {SectionKind::Forms, 6},
                                                      {SectionKind::Attributes, 7}});

        // Exchange plans: attributes 3, templates 4, tabular sections 5,
        // forms 6, commands 7.
        add(u"857c4a91-e5f4-4fac-86ec-787626f1c108", {{SectionKind::Attributes, 3},
                                                      {SectionKind::Templates, 4},
                                                      {SectionKind::TabularSections, 5},
                                                      {SectionKind::Forms, 6},
                                                      {SectionKind::Commands, 7}});

        // Charts of accounts: templates 3, tabular sections 5, forms 6,
        // attributes 7, accounting flags 8, subconto flags 9.
        add(u"238e7e88-3c5f-48b2-8a3b-81ebbecb20ed", {{SectionKind::Templates, 3},
                                                      {SectionKind::TabularSections, 5},
                                                      {SectionKind::Forms, 6},
                                                      {SectionKind::Attributes, 7},
                                                      {SectionKind::AccountingFlags, 8},
                                                      {SectionKind::SubcontoFlags, 9}});

        // Charts of characteristic kinds: attributes 3, templates 4,
        // tabular sections 5, commands 6, forms 7.
        add(u"82a1b659-b220-4d94-a9bd-14d757b95a48", {{SectionKind::Attributes, 3},
                                                      {SectionKind::Templates, 4},
                                                      {SectionKind::TabularSections, 5},
                                                      {SectionKind::Commands, 6},
                                                      {SectionKind::Forms, 7}});

        // Charts of calculation kinds: tabular sections 3, attributes 4,
        // commands 5, templates 6, forms 7.
        add(u"30b100d6-b29f-47ac-aec7-cb8ca8a54767", {{SectionKind::TabularSections, 3},
                                                      {SectionKind::Attributes, 4},
                                                      {SectionKind::Commands, 5},
                                                      {SectionKind::Templates, 6},
                                                      {SectionKind::Forms, 7}});

        // Information registers: resources 3, dimensions 4, forms 5,
        // templates 6, attributes 7, commands 8.
        add(u"13134201-f60b-11d5-a3c7-0050bae0a776", {{SectionKind::Resources, 3},
                                                      {SectionKind::Dimensions, 4},
                                                      {SectionKind::Forms, 5},
                                                      {SectionKind::Templates, 6},
                                                      {SectionKind::Attributes, 7},
                                                      {SectionKind::Commands, 8}});

        // Accumulation registers: templates 3, commands 4, resources 5,
        // attributes 6, dimensions 7, forms 8.
        add(u"b64d9a40-1642-11d6-a3c7-0050bae0a776", {{SectionKind::Templates, 3},
                                                      {SectionKind::Commands, 4},
                                                      {SectionKind::Resources, 5},
                                                      {SectionKind::Attributes, 6},
                                                      {SectionKind::Dimensions, 7},
                                                      {SectionKind::Forms, 8}});

        // Accounting registers: dimensions 3, templates 4, resources 5,
        // commands 6, attributes 7, forms 8.
        add(u"2deed9b8-0056-4ffe-a473-c20a6c32a0bc", {{SectionKind::Dimensions, 3},
                                                      {SectionKind::Templates, 4},
                                                      {SectionKind::Resources, 5},
                                                      {SectionKind::Commands, 6},
                                                      {SectionKind::Attributes, 7},
                                                      {SectionKind::Forms, 8}});

        // Calculation registers: attributes 3, templates 5, resources 6,
        // forms 7, commands 8, dimensions 9.
        add(u"f2de87a8-64e5-45eb-a22d-b3aedab050e7", {{SectionKind::Attributes, 3},
                                                      {SectionKind::Templates, 5},
                                                      {SectionKind::Resources, 6},
                                                      {SectionKind::Forms, 7},
                                                      {SectionKind::Commands, 8},
                                                      {SectionKind::Dimensions, 9}});

        // Business processes: templates 3, forms 4, commands 5, attributes 6,
        // tabular sections 7.
        add(u"fcd3404e-1523-48ce-9bc0-ecdb822684a1", {{SectionKind::Templates, 3},
                                                      {SectionKind::Forms, 4},
                                                      {SectionKind::Commands, 5},
                                                      {SectionKind::Attributes, 6},
                                                      {SectionKind::TabularSections, 7}});

        // Tasks: templates 3, forms 4, attributes 5, tabular sections 7,
        // commands 8.
        add(u"3e63355c-1378-4953-be9b-1deb5fb6bec5", {{SectionKind::Templates, 3},
                                                      {SectionKind::Forms, 4},
                                                      {SectionKind::Attributes, 5},
                                                      {SectionKind::TabularSections, 7},
                                                      {SectionKind::Commands, 8}});

        // Selection criteria: forms and commands.  The tables are located by
        // GUID (00867c40-... are forms, 23fa3b84-... are commands), their
        // indexes are not fixed.
        add(u"3e7bfcc0-067d-11d6-a3c7-0050bae0a776",
            {{SectionKind::Forms, -1}, {SectionKind::Commands, -1}});

        // Settings storages: forms and templates.  The tables are located by
        // GUID (b8533c0c-... are forms, 3daea016-... are templates).
        add(u"46b4cd97-fd13-4eaa-aba2-3bddd7699218",
            {{SectionKind::Forms, -1}, {SectionKind::Templates, -1}});

        return map;
    }();
    return result;
}

/// Module numbers are not a global enumeration: every metadata kind has its own
/// layout of the additional files next to the object text, and 1C itself finds
/// them by that layout.  The numbers below are verified against the reference
/// unpacker `v8unpack` (GPL-3.0, saby-integration) and against element numbers
/// found in real 8.3 sources (ADR-0016).
const std::map<std::u16string, std::vector<ObjectModuleSlot>>& moduleSlots() {
    static const std::map<std::u16string, std::vector<ObjectModuleSlot>> result = [] {
        std::map<std::u16string, std::vector<ObjectModuleSlot>> map;
        const auto add = [&map](const char16_t* categoryGuid,
                                std::initializer_list<ObjectModuleSlot> slots) {
            map.emplace(lowerCase(categoryGuid), std::vector<ObjectModuleSlot>(slots));
        };

        // Constants: the value module and the manager module.
        add(u"0195e80c-b157-11d4-9435-004095e12fc7",
            {{u"Модуль значения константы", 0}, {u"Модуль менеджера", 1}});

        // Catalogs: object module .0, manager module .3.
        add(u"cf4abea6-37b2-11d4-940f-008048da11f9",
            {{u"Модуль объекта", 0}, {u"Модуль менеджера", 3}});

        // Documents: object module .0, manager module .2.
        add(u"061d872a-5787-460e-95ac-ed74ea3a3e84",
            {{u"Модуль объекта", 0}, {u"Модуль менеджера", 2}});

        // Document journals only have a manager module.
        add(u"4612bd75-71b7-4a5c-8cc5-2b0b65f9fa0d", {{u"Модуль менеджера", 1}});

        // Reports and data processors: object module .0, manager module .2.
        add(u"631b75a0-29e2-11d6-a3c7-0050bae0a776",
            {{u"Модуль объекта", 0}, {u"Модуль менеджера", 2}});
        add(u"bf845118-327b-4682-b5c6-285d2a0eb296",
            {{u"Модуль объекта", 0}, {u"Модуль менеджера", 2}});

        // Exchange plans: object module .2, manager module .3.
        add(u"857c4a91-e5f4-4fac-86ec-787626f1c108",
            {{u"Модуль объекта", 2}, {u"Модуль менеджера", 3}});

        // Charts of accounts: object module .14, manager module .15.
        add(u"238e7e88-3c5f-48b2-8a3b-81ebbecb20ed",
            {{u"Модуль объекта", 14}, {u"Модуль менеджера", 15}});

        // Charts of characteristic kinds: object module .15, manager module .16.
        add(u"82a1b659-b220-4d94-a9bd-14d757b95a48",
            {{u"Модуль объекта", 15}, {u"Модуль менеджера", 16}});

        // Charts of calculation kinds: object module .0, manager module .3.
        add(u"30b100d6-b29f-47ac-aec7-cb8ca8a54767",
            {{u"Модуль объекта", 0}, {u"Модуль менеджера", 3}});

        // All data registers: record set module .1, manager module .2.
        add(u"13134201-f60b-11d5-a3c7-0050bae0a776",
            {{u"Модуль набора записей", 1}, {u"Модуль менеджера", 2}});
        add(u"b64d9a40-1642-11d6-a3c7-0050bae0a776",
            {{u"Модуль набора записей", 1}, {u"Модуль менеджера", 2}});
        add(u"f2de87a8-64e5-45eb-a22d-b3aedab050e7",
            {{u"Модуль набора записей", 1}, {u"Модуль менеджера", 2}});

        // Accounting registers keep the same pair in .6 and .7.
        add(u"2deed9b8-0056-4ffe-a473-c20a6c32a0bc",
            {{u"Модуль набора записей", 6}, {u"Модуль менеджера", 7}});

        // Business processes: object module .6, manager module .8.
        add(u"fcd3404e-1523-48ce-9bc0-ecdb822684a1",
            {{u"Модуль объекта", 6}, {u"Модуль менеджера", 8}});

        // Tasks: object module .6, manager module .7.
        add(u"3e63355c-1378-4953-be9b-1deb5fb6bec5",
            {{u"Модуль объекта", 6}, {u"Модуль менеджера", 7}});

        // Common modules keep their only module in .0.
        add(kCommonModulesGuid, {{u"Модуль", 0}});

        // Common commands keep the command module in .2.
        add(u"2f1a5187-fb0e-4b05-9489-dc5dd6412348", {{u"Модуль команды", 2}});

        // HTTP and web services keep their module in .0.  `v8unpack` does not
        // unpack them, but the element holds a regular module container.
        add(u"0fffc09c-8f4c-47cc-b41c-8d5c5a221d79", {{u"Модуль", 0}});
        add(u"8657032e-7740-4e1d-a3ba-5dd6e8afb78f", {{u"Модуль", 0}});

        // Settings storages only have a manager module, in .8.
        add(u"46b4cd97-fd13-4eaa-aba2-3bddd7699218", {{u"Модуль менеджера", 8}});

        return map;
    }();
    return result;
}

} // namespace

const std::vector<CategoryInfo>& categories() {
    static const std::vector<CategoryInfo> result = [] {
        std::vector<CategoryInfo> list;
        list.reserve(std::size(kCategoryDefinitions));
        for (const CategoryDefinition& definition : kCategoryDefinitions) {
            list.push_back(CategoryInfo{definition.guid, definition.title, definition.typeTitle});
        }
        return list;
    }();
    return result;
}

const CategoryInfo* category(std::u16string_view guid) {
    for (const CategoryInfo& info : categories()) {
        if (equalsIgnoreCase(info.guid, guid)) {
            return &info;
        }
    }
    return nullptr;
}

const std::vector<ObjectModuleSlot>& objectModuleSlots(std::u16string_view categoryGuid) {
    static const std::vector<ObjectModuleSlot> none;
    const auto it = moduleSlots().find(lowerCase(categoryGuid));
    return it != moduleSlots().end() ? it->second : none;
}

int defaultObjectModuleIndex(std::u16string_view categoryGuid) {
    if (!equalsIgnoreCase(kCommonModulesGuid, categoryGuid)) {
        return -1;
    }
    // The slot table above gives a common module exactly one module.  The check
    // stays so that a future table change cannot produce a dangling index.
    return objectModuleSlots(categoryGuid).empty() ? -1 : 0;
}

std::u16string sectionGuid(SectionKind kind) {
    switch (kind) {
    case SectionKind::Templates:
        return u"3daea016-69b7-4ed4-9453-127911372fe6";
    case SectionKind::Commands:
        return u"4fe87c89-9ad4-43f6-9fdb-9dc83b3879c6";
    case SectionKind::TabularSections:
        return u"932159f9-95b2-4e76-a8dd-8849fe5c5ded";
    case SectionKind::Attributes:
        return u"cf4abea7-37b2-11d4-940f-008048da11f9";
    case SectionKind::Forms:
        return u"fdf816d2-1ead-11d5-b975-0050bae0a95d";
    case SectionKind::TabularAttributes:
        return u"888744e1-b616-11d4-9436-004095e12fc7";
    case SectionKind::Dimensions:
    case SectionKind::Resources:
    case SectionKind::AccountingFlags:
    case SectionKind::SubcontoFlags:
    case SectionKind::Values:
    case SectionKind::Columns:
    case SectionKind::JournalColumns:
        break;
    }
    return std::u16string();
}

std::u16string sectionTitle(SectionKind kind) {
    switch (kind) {
    case SectionKind::Templates:
        return u"Макеты";
    case SectionKind::Commands:
        return u"Команды";
    case SectionKind::TabularSections:
        return u"Табличные части";
    case SectionKind::Attributes:
        return u"Реквизиты";
    case SectionKind::Forms:
        return u"Формы";
    case SectionKind::TabularAttributes:
        return u"Реквизиты табличной части";
    case SectionKind::Dimensions:
        return u"Измерения";
    case SectionKind::Resources:
        return u"Ресурсы";
    case SectionKind::AccountingFlags:
        return u"Признаки учета";
    case SectionKind::SubcontoFlags:
        return u"Признаки учета субконто";
    case SectionKind::Values:
        return u"Значения";
    case SectionKind::Columns:
        return u"Колонки";
    case SectionKind::JournalColumns:
        return u"Графы";
    }
    return u"Состав";
}

std::u16string sectionEntryTitle(SectionKind kind) {
    switch (kind) {
    case SectionKind::Templates:
        return u"Макет";
    case SectionKind::Commands:
        return u"Команда";
    case SectionKind::TabularSections:
        return u"Табличная часть";
    case SectionKind::Attributes:
        return u"Реквизит";
    case SectionKind::Forms:
        return u"Форма";
    case SectionKind::TabularAttributes:
        return u"Реквизит";
    case SectionKind::Dimensions:
        return u"Измерение";
    case SectionKind::Resources:
        return u"Ресурс";
    case SectionKind::AccountingFlags:
        return u"Признак учета";
    case SectionKind::SubcontoFlags:
        return u"Признак учета субконто";
    case SectionKind::Values:
        return u"Значение";
    case SectionKind::Columns:
        return u"Колонка";
    case SectionKind::JournalColumns:
        return u"Графа";
    }
    return u"Элемент";
}

bool sectionKindForTableGuid(std::u16string_view tableGuid, SectionKind* kind) {
    if (tableGuid.empty()) {
        return false;
    }
    for (const TableGuidDefinition& definition : kSectionTableGuids) {
        if (equalsIgnoreCase(definition.guid, tableGuid)) {
            if (kind != nullptr) {
                *kind = definition.kind;
            }
            return true;
        }
    }
    return false;
}

const std::vector<SectionLayout>* layoutForCategory(std::u16string_view categoryGuid) {
    const auto it = layouts().find(lowerCase(categoryGuid));
    return it != layouts().end() ? &it->second : nullptr;
}

bool hasComposition(std::u16string_view categoryGuid) {
    return layoutForCategory(categoryGuid) != nullptr;
}

std::u16string zeroGuidText() {
    return u"00000000-0000-0000-0000-000000000000";
}

} // namespace v8::metadata::cf
