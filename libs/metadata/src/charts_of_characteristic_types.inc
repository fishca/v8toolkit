/// План видов характеристик: физическая таблица `_Chrc<номер>`, её дескриптор,
/// запись `DBSCHEMA` и строка `DBNames` (ADR-0123).
///
/// Замер 8.3.27: планы `ТестПВХ` и `ТестПВХ5` с разными длинами кода и
/// наименования и с иерархией загружены в пустую базу через `ibcmd config
/// import` + `config apply`.  Платформа завела таблицу `_Chrc<NN>` с полями
/// `_IDRREF`, `_VERSION`, `_MARKED`, `_PREDEFINEDID`, `_CODE` (NVC),
/// `_DESCRIPTION` (NVC) и `_TYPE` (I, допускает NULL); у иерархического плана
/// добавляются `_PARENTIDRREF` и `_FOLDER` (L).  Индексы: `_IDRREFIDX`
/// (уникальный), `_CHRC<NN>_1` (неуникальный по `_PREDEFINEDID`),
/// `_CHRC<NN>_2` (`_CODE`, `_IDRREF`), `_CHRC<NN>_3` (`_DESCRIPTION`,
/// `_IDRREF`); у иерархического — ещё `_4` (`_PARENTIDRREF`, `_FOLDER`,
/// `_CODE`, `_IDRREF`) и `_5` (`_PARENTIDRREF`, `_FOLDER`, `_DESCRIPTION`,
/// `_IDRREF`).  В `DBSCHEMA` таблица называется `Chrc<NN>`, в `DBNames` —
/// `{uuid,"Chrc",NN}`.
///
/// Ширина ключа строкового поля — как у справочника (`длина * 2 + 2`); тип
/// значения характеристик хранится отдельным полем `_TYPE` и на раскладку
/// таблицы не влияет (замер: план с типами и без них дал одну и ту же таблицу).

namespace {

#include "chart_of_characteristic_types_attributes.h"

/// Имя таблицы плана видов характеристик в 1CD: `_Chrc86`.
std::u16string chartOfCharacteristicTypesTableName(std::uint32_t number) {
    return u"_Chrc" + numberText(number);
}

/// Имя той же таблицы в `DBSCHEMA`: `Chrc86`.
std::u16string chartOfCharacteristicTypesSchemaName(std::uint32_t number) {
    return u"Chrc" + numberText(number);
}

/// Ширина ключа строкового поля: как у справочника (`длина * 2 + 2`).
std::uint32_t chartOfCharacteristicTypesStringWidth(std::uint32_t length) {
    return length * 2 + 2;
}

/// Блок типов стандартных реквизитов плана: части блока склеиваются — в один
/// строковый литерал MSVC блок не помещается (ADR-0123).  Блок не зависит от
/// свойств вида: замер с другими длинами кода и наименования и с иерархией дал
/// тот же текст.
std::u16string chartOfCharacteristicTypesStandardAttributes() {
    std::u16string text;
    for (const char16_t* part : kChartOfCharacteristicTypesStandardAttributesParts) {
        text += part;
    }
    return text;
}

/// Верхний регистр имени таблицы — им называются индексы.
std::u16string chartOfCharacteristicTypesUpper(std::u16string text) {
    for (char16_t& ch : text) {
        if (ch >= u'a' && ch <= u'z') {
            ch = static_cast<char16_t>(ch - u'a' + u'A');
        }
    }
    return text;
}

/// Дескриптор таблицы плана: базовые поля, поля кода/наименования/типа и
/// (у иерархического плана) родитель с признаком папки; индексы платформы.
std::u16string buildChartOfCharacteristicTypesTableDescriptor(std::uint32_t number,
                                                              std::uint32_t codeLength,
                                                              std::uint32_t descriptionLength,
                                                              bool hierarchical) {
    const std::u16string table = chartOfCharacteristicTypesTableName(number);
    const std::u16string crlf = u"\n";
    std::u16string fields;
    const auto appendLine = [&](const std::u16string& line) {
        if (!fields.empty()) {
            fields += u"," + crlf;
        }
        fields += line;
    };
    appendLine(u"{\"_IDRREF\",\"B\",0,16,0,\"CS\"}");
    appendLine(u"{\"_VERSION\",\"RV\",0,0,0,\"CS\"}");
    appendLine(u"{\"_MARKED\",\"L\",0,0,0,\"CS\"}");
    appendLine(u"{\"_PREDEFINEDID\",\"B\",0,16,0,\"CS\"}");
    if (hierarchical) {
        appendLine(u"{\"_PARENTIDRREF\",\"B\",0,16,0,\"CS\"}");
        appendLine(u"{\"_FOLDER\",\"L\",0,0,0,\"CS\"}");
    }
    appendLine(u"{\"_CODE\",\"NVC\",0," + numberText(codeLength) + u",0,\"CI\"}");
    appendLine(u"{\"_DESCRIPTION\",\"NVC\",0," + numberText(descriptionLength) + u",0,\"CI\"}");
    appendLine(u"{\"_TYPE\",\"I\",1,0,0,\"CS\"}");

    const std::u16string upper = chartOfCharacteristicTypesUpper(table);
    const std::u16string codeWidth =
        numberText(chartOfCharacteristicTypesStringWidth(codeLength));
    const std::u16string descriptionWidth =
        numberText(chartOfCharacteristicTypesStringWidth(descriptionLength));
    std::u16string text;
    text += u"{\"" + table + u"\",0," + crlf;
    text += u"{\"Fields\"," + crlf;
    text += fields + crlf;
    text += u"}," + crlf;
    text += u"{\"Indexes\"," + crlf;
    std::u16string indexes;
    const auto appendIndex = [&](const std::u16string& index) {
        if (!indexes.empty()) {
            indexes += u"," + crlf;
        }
        indexes += index;
    };
    appendIndex(u"{\"_IDRREFIDX\",1," + crlf + u"{\"_IDRREF\",16}" + crlf + u"}");
    appendIndex(u"{\"" + upper + u"_1\",0," + crlf + u"{\"_PREDEFINEDID\",16}" + crlf + u"}");
    appendIndex(u"{\"" + upper + u"_2\",1," + crlf + u"{\"_CODE\"," + codeWidth + u"}," + crlf +
                u"{\"_IDRREF\",16}" + crlf + u"}");
    appendIndex(u"{\"" + upper + u"_3\",1," + crlf + u"{\"_DESCRIPTION\"," + descriptionWidth +
                u"}," + crlf + u"{\"_IDRREF\",16}" + crlf + u"}");
    if (hierarchical) {
        appendIndex(u"{\"" + upper + u"_4\",1," + crlf + u"{\"_PARENTIDRREF\",16}," + crlf +
                    u"{\"_FOLDER\",1}," + crlf + u"{\"_CODE\"," + codeWidth + u"}," + crlf +
                    u"{\"_IDRREF\",16}" + crlf + u"}");
        appendIndex(u"{\"" + upper + u"_5\",1," + crlf + u"{\"_PARENTIDRREF\",16}," + crlf +
                    u"{\"_FOLDER\",1}," + crlf + u"{\"_DESCRIPTION\"," + descriptionWidth +
                    u"}," + crlf + u"{\"_IDRREF\",16}" + crlf + u"}");
    }
    text += indexes + crlf;
    text += u"}," + crlf;
    text += u"{\"Recordlock\",\"0\"}," + crlf;
    text += u"{\"Files\",0,0,0}" + crlf;
    text += u"}";
    return text;
}

/// Размеры ключей индексов в байтах — по ним движок строит индексы таблицы.
std::vector<v8::storage::NewTableIndex> chartOfCharacteristicTypesIndexes(
    std::uint32_t codeLength, std::uint32_t descriptionLength, bool hierarchical) {
    const std::uint32_t code = chartOfCharacteristicTypesStringWidth(codeLength);
    const std::uint32_t description =
        chartOfCharacteristicTypesStringWidth(descriptionLength);
    std::vector<v8::storage::NewTableIndex> indexes{
        {16, true},
        {16, false},
        {code + 16, true},
        {description + 16, true},
    };
    if (hierarchical) {
        indexes.push_back({16 + 1 + code + 16, true});
        indexes.push_back({16 + 1 + description + 16, true});
    }
    return indexes;
}

/// Запись `DBSCHEMA` плана: поля `ID`/`Version`/`Marked`/`PredefinedID`
/// (+`ParentID`/`Folder` у иерархического), `Code`/`Description`/`Type` и
/// индексы платформы (замер ADR-0123).
std::u16string buildChartOfCharacteristicTypesSchemaEntry(std::uint32_t number,
                                                          std::uint32_t codeLength,
                                                          std::uint32_t descriptionLength,
                                                          bool hierarchical) {
    const std::u16string table = chartOfCharacteristicTypesSchemaName(number);
    const std::u16string crlf = u"\r\n";
    const std::u16string codeType = numberText(0x80000000ull + codeLength);
    const std::u16string descriptionType = numberText(0x80000000ull + descriptionLength);
    std::u16string text;
    text += u"{\"" + table + u"\",\"N\"," + numberText(number) + u",\"\"," + crlf;
    text += u"{" + numberText(hierarchical ? 9 : 7) + u"," + crlf;
    text += u"{\"ID\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"R\",0,0,\"" + table + u"\",2}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Version\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"V\",0,0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Marked\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"L\",0,0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"PredefinedID\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"B\",16,0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    if (hierarchical) {
        text += u"{\"ParentID\",0," + crlf;
        text += u"{1," + crlf;
        text += u"{\"R\",0,0,\"" + table + u"\",3}" + crlf;
        text += u"},\"\",0}," + crlf;
        text += u"{\"Folder\",0," + crlf;
        text += u"{1," + crlf;
        text += u"{\"L\",0,0,\"\",0}" + crlf;
        text += u"},\"\",0}," + crlf;
    }
    text += u"{\"Code\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"S\"," + codeType + u",0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Description\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"S\"," + descriptionType + u",0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Type\",1," + crlf;
    text += u"{1," + crlf;
    text += u"{\"B\",2147483648,0,\"\",0}" + crlf;
    text += u"},\"\",0}" + crlf;
    text += u"}," + crlf;
    text += u"{0}," + crlf;
    text += u"{" + numberText(hierarchical ? 5 : 3) + u"," + crlf;
    std::u16string indexEntries;
    const auto appendIndexEntry = [&](const std::u16string& index) {
        if (!indexEntries.empty()) {
            indexEntries += u"," + crlf;
        }
        indexEntries += index;
    };
    appendIndexEntry(u"{\"ByPredefinedIDNotUniq\",0," + crlf +
                     u"{1,\"PredefinedID\"},0,0,0," + crlf + u"{0},0,0}");
    appendIndexEntry(u"{\"ByCode\",1," + crlf + u"{2,\"Code\",\"ID\"},0,0,0," + crlf +
                     u"{0},0,0}");
    appendIndexEntry(u"{\"ByDescr\",1," + crlf + u"{2,\"Description\",\"ID\"},0,0,0," + crlf +
                     u"{0},0,0}");
    if (hierarchical) {
        appendIndexEntry(u"{\"ByParentCode\",1," + crlf +
                         u"{4,\"ParentID\",\"Folder\",\"Code\",\"ID\"},0,0,0," + crlf +
                         u"{0},0,0}");
        appendIndexEntry(u"{\"ByParentDescr\",1," + crlf +
                         u"{4,\"ParentID\",\"Folder\",\"Description\",\"ID\"},0,0,0," + crlf +
                         u"{0},0,0}");
    }
    text += indexEntries + crlf;
    text += u"},1,\"R\"," + crlf;
    text += u"{0}," + crlf;
    text += u"{0},\"\",0,0}";
    return text;
}

/// Создаёт физическую таблицу плана вместе с записью `DBSCHEMA` и строкой
/// `DBNames`: номер — следующая свободная позиция внешнего счётчика
/// `DBNames` (у плана одна таблица, счётчик растёт на единицу).
bool createChartOfCharacteristicTypesTable(DatabaseEditor& editor,
                                           const std::u16string& objectUuid,
                                           std::uint32_t codeLength,
                                           std::uint32_t descriptionLength, bool hierarchical,
                                           std::uint32_t* tableNumber, std::u16string* error) {
    std::u16string dbNamesText;
    std::uint32_t dbNamesRecord = 0;
    if (!readDbNames(editor, dbNamesText, dbNamesRecord, error)) {
        return false;
    }
    ListBounds bounds;
    if (!findTwoLevelList(dbNamesText, bounds, error)) {
        return false;
    }
    const auto table = static_cast<std::uint32_t>(counterAt(dbNamesText, bounds.outerStart) + 1);
    const std::u16string tableName = chartOfCharacteristicTypesTableName(table);
    if (editor.findTable(tableName) != nullptr) {
        setError(error, u"Таблица " + tableName + u" уже есть в базе");
        return false;
    }
    v8::storage::NewTableSpec spec;
    spec.descriptor =
        buildChartOfCharacteristicTypesTableDescriptor(table, codeLength, descriptionLength,
                                                       hierarchical);
    spec.indexes = chartOfCharacteristicTypesIndexes(codeLength, descriptionLength, hierarchical);
    v8::storage::TableLocations locations;
    if (!editor.createTable(spec, &locations, error)) {
        return false;
    }
    if (!addSchemaEntryText(editor, buildChartOfCharacteristicTypesSchemaEntry(
                                        table, codeLength, descriptionLength, hierarchical),
                            error)) {
        return false;
    }
    if (!addTableToDbNames(editor, dbNamesText, dbNamesRecord, objectUuid, u"Chrc", table, 1,
                           error)) {
        return false;
    }
    if (tableNumber != nullptr) {
        *tableNumber = table;
    }
    return true;
}

} // namespace
