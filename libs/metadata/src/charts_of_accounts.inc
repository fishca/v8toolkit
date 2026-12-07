/// План счетов: физическая таблица `_Acc<номер>`, её дескриптор, запись
/// `DBSCHEMA` и строка `DBNames` (ADR-0120).
///
/// Замер 8.3.27: план `ТестовыйПлан` с длиной кода 8 и длиной наименования
/// 120 загружен в пустую базу через `ibcmd config import` + `config apply`;
/// платформа завела таблицу `_Acc54` с полями `_IDRREF`, `_VERSION`,
/// `_MARKED`, `_PREDEFINEDID`, `_PARENTIDRREF`, `_CODE` (NVC 8),
/// `_DESCRIPTION` (NVC 120), `_ORDERFIELD` (NVC 8), `_KIND` (N1) и
/// `_OFFBALANCE` (L) и семью индексами (`_IDRREFIDX`, `_ACC<NN>_1…_7`).
/// В `DBSCHEMA` она называется `Acc<NN>`, в `DBNames` — `{uuid,"Acc",NN}`.
///
/// Реквизиты, признаки учёта и субконто при создании не пишутся: коллекции
/// остаются пустыми, длина кода и наименования — платформенные (8 и 120).

namespace {

#include "chart_of_accounts_attributes.h"

constexpr std::uint32_t kChartOfAccountsCodeLength = 8;
constexpr std::uint32_t kChartOfAccountsDescriptionLength = 120;

/// Блок типов стандартных реквизитов: шаблон блока с заполнителями
/// `@ATTRMAPn@` заменяется картами типов (замер ADR-0120).  Собранный текст
/// побайтно совпадает с платформенным описателем плана без реквизитов.
std::u16string chartOfAccountsStandardAttributes() {
    std::u16string text = kChartOfAccountsStandardAttributesTemplate;
    const std::u16string_view maps[] = {
        kChartOfAccountsAttributeMap0, kChartOfAccountsAttributeMap1,
        kChartOfAccountsAttributeMap2, kChartOfAccountsAttributeMap3,
        kChartOfAccountsAttributeMap4, kChartOfAccountsAttributeMap5,
    };
    for (std::size_t i = 0; i < std::size(maps); ++i) {
        std::u16string placeholder = u"@ATTRMAP" + numberText(i) + u"@";
        std::size_t position = text.find(placeholder);
        while (position != std::u16string::npos) {
            text.replace(position, placeholder.size(), maps[i]);
            position = text.find(placeholder, position + maps[i].size());
        }
    }
    return text;
}

/// Имя таблицы плана счетов в 1CD: `_Acc54`.
std::u16string chartOfAccountsTableName(std::uint32_t number) {
    return u"_Acc" + numberText(number);
}

/// Имя той же таблицы в `DBSCHEMA`: `Acc54`.
std::u16string chartOfAccountsSchemaName(std::uint32_t number) {
    return u"Acc" + numberText(number);
}

/// Ширина ключа строкового поля: как у справочника (`длина * 2 + 2`).
std::uint32_t chartOfAccountsStringWidth(std::uint32_t length) {
    return length * 2 + 2;
}

/// Дескриптор таблицы плана: десять стандартных полей и восемь индексов —
/// платформа пишет их для плана без реквизитов и признаков учёта.
std::u16string buildChartOfAccountsTableDescriptor(std::uint32_t number) {
    const std::u16string table = chartOfAccountsTableName(number);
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
    appendLine(u"{\"_PARENTIDRREF\",\"B\",0,16,0,\"CS\"}");
    appendLine(u"{\"_CODE\",\"NVC\",0," + numberText(kChartOfAccountsCodeLength) + u",0,\"CI\"}");
    appendLine(u"{\"_DESCRIPTION\",\"NVC\",0," + numberText(kChartOfAccountsDescriptionLength) +
               u",0,\"CI\"}");
    appendLine(u"{\"_ORDERFIELD\",\"NVC\",0," + numberText(kChartOfAccountsCodeLength) +
               u",0,\"CI\"}");
    appendLine(u"{\"_KIND\",\"N\",0,1,0,\"CI\"}");
    appendLine(u"{\"_OFFBALANCE\",\"L\",0,0,0,\"CI\"}");

    std::u16string upper = table;
    for (char16_t& ch : upper) {
        if (ch >= u'a' && ch <= u'z') {
            ch = static_cast<char16_t>(ch - u'a' + u'A');
        }
    }
    const std::u16string codeWidth = numberText(chartOfAccountsStringWidth(kChartOfAccountsCodeLength));
    const std::u16string descriptionWidth =
        numberText(chartOfAccountsStringWidth(kChartOfAccountsDescriptionLength));
    std::u16string text;
    text += u"{\"" + table + u"\",0," + crlf;
    text += u"{\"Fields\"," + crlf;
    text += fields + crlf;
    text += u"}," + crlf;
    text += u"{\"Indexes\"," + crlf;
    text += u"{\"_IDRREFIDX\",1," + crlf;
    text += u"{\"_IDRREF\",16}" + crlf;
    text += u"}," + crlf;
    text += u"{\"" + upper + u"_1\",0," + crlf;
    text += u"{\"_PREDEFINEDID\",16}" + crlf;
    text += u"}," + crlf;
    text += u"{\"" + upper + u"_2\",1," + crlf;
    text += u"{\"_CODE\"," + codeWidth + u"}," + crlf;
    text += u"{\"_IDRREF\",16}" + crlf;
    text += u"}," + crlf;
    text += u"{\"" + upper + u"_3\",1," + crlf;
    text += u"{\"_PARENTIDRREF\",16}," + crlf;
    text += u"{\"_CODE\"," + codeWidth + u"}," + crlf;
    text += u"{\"_IDRREF\",16}" + crlf;
    text += u"}," + crlf;
    text += u"{\"" + upper + u"_4\",1," + crlf;
    text += u"{\"_DESCRIPTION\"," + descriptionWidth + u"}," + crlf;
    text += u"{\"_IDRREF\",16}" + crlf;
    text += u"}," + crlf;
    text += u"{\"" + upper + u"_5\",1," + crlf;
    text += u"{\"_PARENTIDRREF\",16}," + crlf;
    text += u"{\"_DESCRIPTION\"," + descriptionWidth + u"}," + crlf;
    text += u"{\"_IDRREF\",16}" + crlf;
    text += u"}," + crlf;
    text += u"{\"" + upper + u"_6\",1," + crlf;
    text += u"{\"_ORDERFIELD\"," + codeWidth + u"}," + crlf;
    text += u"{\"_IDRREF\",16}" + crlf;
    text += u"}," + crlf;
    text += u"{\"" + upper + u"_7\",1," + crlf;
    text += u"{\"_PARENTIDRREF\",16}," + crlf;
    text += u"{\"_ORDERFIELD\"," + codeWidth + u"}," + crlf;
    text += u"{\"_IDRREF\",16}" + crlf;
    text += u"}" + crlf;
    text += u"}," + crlf;
    text += u"{\"Recordlock\",\"0\"}," + crlf;
    text += u"{\"Files\",0,0,0}" + crlf;
    text += u"}";
    return text;
}

/// Индексы таблицы плана в порядке дескриптора: `_IDRREFIDX` уникальный,
/// `_ACC<NN>_1` неуникальный (по `_PREDEFINEDID`), остальные — уникальные.
std::vector<v8::storage::NewTableIndex> chartOfAccountsIndexes() {
    const std::uint32_t code = chartOfAccountsStringWidth(kChartOfAccountsCodeLength);
    const std::uint32_t description =
        chartOfAccountsStringWidth(kChartOfAccountsDescriptionLength);
    return {
        {16, true},
        {16, false},
        {code + 16, true},
        {16 + code + 16, true},
        {description + 16, true},
        {16 + description + 16, true},
        {code + 16, true},
        {16 + code + 16, true},
    };
}

/// Запись `DBSCHEMA` плана: поля `ID`/`Version`/`Marked`/`PredefinedID`/
/// `ParentID`/`Code`/`Description`/`OrderField`/`Kind`/`OffBalance` и семь
/// индексов платформы (замер ADR-0120).
std::u16string buildChartOfAccountsSchemaEntry(std::uint32_t number) {
    const std::u16string table = chartOfAccountsSchemaName(number);
    const std::u16string crlf = u"\r\n";
    const std::u16string codeLength =
        numberText(0x80000000ull + kChartOfAccountsCodeLength);
    const std::u16string descriptionLength =
        numberText(0x80000000ull + kChartOfAccountsDescriptionLength);
    std::u16string text;
    text += u"{\"" + table + u"\",\"N\"," + numberText(number) + u",\"\"," + crlf;
    text += u"{10," + crlf;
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
    text += u"{\"ParentID\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"R\",0,0,\"" + table + u"\",3}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Code\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"S\"," + codeLength + u",0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Description\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"S\"," + descriptionLength + u",0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"OrderField\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"S\"," + codeLength + u",0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Kind\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"N\",1,0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"OffBalance\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"L\",0,0,\"\",0}" + crlf;
    text += u"},\"\",0}" + crlf;
    text += u"}," + crlf;
    text += u"{0}," + crlf;
    text += u"{7," + crlf;
    text += u"{\"ByPredefinedIDNotUniq\",0," + crlf;
    text += u"{1,\"PredefinedID\"},0,0,0," + crlf;
    text += u"{0},0,0}," + crlf;
    text += u"{\"ByCode\",1," + crlf;
    text += u"{2,\"Code\",\"ID\"},0,0,0," + crlf;
    text += u"{0},0,0}," + crlf;
    text += u"{\"ByParentCode\",1," + crlf;
    text += u"{3,\"ParentID\",\"Code\",\"ID\"},0,0,0," + crlf;
    text += u"{0},0,0}," + crlf;
    text += u"{\"ByDescr\",1," + crlf;
    text += u"{2,\"Description\",\"ID\"},0,0,0," + crlf;
    text += u"{0},0,0}," + crlf;
    text += u"{\"ByParentDescr\",1," + crlf;
    text += u"{3,\"ParentID\",\"Description\",\"ID\"},0,0,0," + crlf;
    text += u"{0},0,0}," + crlf;
    text += u"{\"ByOrder\",1," + crlf;
    text += u"{2,\"OrderField\",\"ID\"},0,0,0," + crlf;
    text += u"{0},0,0}," + crlf;
    text += u"{\"ByParentOrder\",1," + crlf;
    text += u"{3,\"ParentID\",\"OrderField\",\"ID\"},0,0,0," + crlf;
    text += u"{0},0,0}" + crlf;
    text += u"},1,\"R\"," + crlf;
    text += u"{0}," + crlf;
    text += u"{0},\"\",0,0}";
    return text;
}

/// Создаёт физическую таблицу плана вместе с записью `DBSCHEMA` и строкой
/// `DBNames`: номер — следующая свободная позиция внешнего счётчика
/// `DBNames` (как у остальных видов с одной таблицей).
bool createChartOfAccountsTable(DatabaseEditor& editor, const std::u16string& objectUuid,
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
    const std::u16string tableName = chartOfAccountsTableName(table);
    if (editor.findTable(tableName) != nullptr) {
        setError(error, u"Таблица " + tableName + u" уже есть в базе");
        return false;
    }
    v8::storage::NewTableSpec spec;
    spec.descriptor = buildChartOfAccountsTableDescriptor(table);
    spec.indexes = chartOfAccountsIndexes();
    v8::storage::TableLocations locations;
    if (!editor.createTable(spec, &locations, error)) {
        return false;
    }
    if (!addSchemaEntryText(editor, buildChartOfAccountsSchemaEntry(table), error)) {
        return false;
    }
    if (!addTableToDbNames(editor, dbNamesText, dbNamesRecord, objectUuid, u"Acc", table, 1,
                           error)) {
        return false;
    }
    if (tableNumber != nullptr) {
        *tableNumber = table;
    }
    return true;
}

} // namespace
