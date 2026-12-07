/// Регистры бухгалтерии: поля описателя, физические таблицы движений
/// `_AccRg<номер>`, итогов по счетам `_AccRgAT0<номер>`, итогов по
/// корреспонденциям `_AccRgCT<номер>` и опций `_AccRgOpt<номер>` (ADR-0121).
///
/// Замер 8.3.27: измерения лежат в коллекции `35b63b9d-…` элементами
/// `{6,<ядро>,1,<метка>,1,0,1}`, ресурсы — в `63405499-…` элементами
/// `{2,<ядро>,1,<метка>,<метка>,1}`; запись коллекции обёрнута в `{элемент,0}`.
/// Ядро поля то же, что у регистра накопления, но после метки стоит `2,0`
/// (у регистра накопления — `2,1`).
///
/// Платформа не принимает регистр без ресурсов («У регистра не определено ни
/// одного ресурса») и без документа-регистратора («Ни один из документов не
/// является регистратором»); измерений может не быть.  Ресурсы числовые.
///
/// Состав таблиц зависит от настроек: `_PERIODADJUSTMENT` есть только при
/// ненулевом `PeriodAdjustmentLength`; `_SPLITTER` в таблицах итогов — только
/// при включённом `EnableTotalsSplitting`; таблица `_AccRgCT` — только при
/// корреспонденции.

namespace {

#include "accounting_register_attributes.h"

constexpr char16_t kAccountingRegisterDimensionCollection[] =
    u"35b63b9d-0adf-4625-a047-10ae874c19a3";
constexpr char16_t kAccountingRegisterResourceCollection[] =
    u"63405499-7491-4ce3-ac72-43433cbe4112";
constexpr char16_t kAccountingFieldLabel[] = u"00000000-0000-0000-0000-000000000000";

/// Заменяет все вхождения заполнителя `marker` на `value`.
void replaceAll(std::u16string& text, std::u16string_view marker, std::u16string_view value) {
    std::size_t position = text.find(marker);
    while (position != std::u16string::npos) {
        text.replace(position, marker.size(), value);
        position = text.find(marker, position + value.size());
    }
}

/// Блок стандартных реквизитов по картам типов: у корреспондирующего регистра
/// на один реквизит меньше (нет `-9` «Счёт»).
std::u16string accountingStandardAttributes(bool correspondence) {
    std::u16string text = correspondence
                              ? kAccountingCorrespondenceStandardAttributesTemplate
                              : kAccountingStandardAttributesTemplate;
    replaceAll(text, u"@ATTRMAP0@", kAccountingAttributeMap);
    replaceAll(text, u"@ATTRMAP1@", kAccountingAttributeMapRecorder);
    replaceAll(text, u"@ATTRMAP2@", kAccountingAttributeMapPeriod);
    return text;
}

/// Имя таблицы движений в 1CD: `_AccRg217`.
std::u16string accountingRegisterTableName(std::uint32_t number) {
    return u"_AccRg" + numberText(number);
}

/// Имя той же таблицы в `DBSCHEMA`: `AccRg217`.
std::u16string accountingRegisterSchemaName(std::uint32_t number) {
    return u"AccRg" + numberText(number);
}

/// Таблица итогов по счетам: `_AccRgAT0<номер>`.
std::u16string accountingRegisterTotalsTableName(std::uint32_t number) {
    return u"_AccRgAT0" + numberText(number);
}

std::u16string accountingRegisterTotalsSchemaName(std::uint32_t number) {
    return u"AccRgAT0" + numberText(number);
}

/// Таблица итогов по корреспонденциям: `_AccRgCT<номер>`.
std::u16string accountingRegisterCorrTableName(std::uint32_t number) {
    return u"_AccRgCT" + numberText(number);
}

std::u16string accountingRegisterCorrSchemaName(std::uint32_t number) {
    return u"AccRgCT" + numberText(number);
}

/// Таблица опций итогов: `_AccRgOpt<номер>`.
std::u16string accountingRegisterOptionsTableName(std::uint32_t number) {
    return u"_AccRgOpt" + numberText(number);
}

std::u16string accountingRegisterOptionsSchemaName(std::uint32_t number) {
    return u"AccRgOpt" + numberText(number);
}

/// Верхний регистр имени таблицы — им называются индексы.
std::u16string accountingUpper(std::u16string text) {
    for (char16_t& ch : text) {
        if (ch >= u'a' && ch <= u'z') {
            ch = static_cast<char16_t>(ch - u'a' + u'A');
        }
    }
    return text;
}

/// Ширина поля в ключе индекса (байты).  У строки — `3·длина + 2`, как у
/// платформы (замер: строка длиной 5 занимает в ключе 17 байт), у числа —
/// `(разряды + 2) / 2`, у даты — 7, ссылки — 16, булева — 1.
std::uint32_t accountingFieldKeyWidth(const AttributeResult& attribute) {
    switch (attribute.kind) {
    case AttributeKind::Reference:
        return 16;
    case AttributeKind::Number:
        return (attribute.digits + 2) / 2;
    case AttributeKind::Date:
        return 7;
    case AttributeKind::Boolean:
        return 1;
    case AttributeKind::String:
    default:
        return attribute.length * 3 + 2;
    }
}

/// Поле измерения в таблице движений: у строки поле регистронезависимо (CI),
/// у ссылки и числа — CS; NULL-признака нет.
std::u16string accountingMovementFieldLine(std::uint32_t fieldNumber,
                                           const AttributeResult& attribute) {
    const std::u16string name = attributeFieldName(fieldNumber, attribute.kind);
    switch (attribute.kind) {
    case AttributeKind::Number:
        return u"{\"" + name + u"\",\"N\",0," + numberText(attribute.digits) + u"," +
               numberText(attribute.fraction) + u",\"CS\"}";
    case AttributeKind::Date:
        return u"{\"" + name + u"\",\"D\",0,0,0,\"CS\"}";
    case AttributeKind::Boolean:
        return u"{\"" + name + u"\",\"L\",0,0,0,\"CS\"}";
    case AttributeKind::Reference:
        return u"{\"" + name + u"\",\"B\",0,16,0,\"CS\"}";
    case AttributeKind::String:
    default:
        return u"{\"" + name + u"\",\"NVC\",0," + numberText(attribute.length) + u",0,\"CI\"}";
    }
}

/// Поле ресурса в таблице итогов: число расширяется на шесть разрядов
/// (замер: ресурс `N15,2` в итогах стал `N21,2`), поле допускает NULL.
std::u16string accountingTotalsFieldLine(const std::u16string& fieldName,
                                         const AttributeResult& attribute) {
    return u"{\"" + fieldName + u"\",\"N\",1," + numberText(attribute.digits + 6) + u"," +
           numberText(attribute.fraction) + u",\"CS\"}";
}

/// Имя ресурса в таблице итогов — `_FLD<n>`.
std::u16string accountingTotalsFieldName(std::uint32_t fieldNumber) {
    return u"_FLD" + numberText(fieldNumber);
}

/// Поле `DBSCHEMA`: логическое имя, признак NULL и тип.
std::u16string accountingSchemaField(std::u16string_view name, std::u16string_view type,
                                     bool nullable) {
    std::u16string text = u"{\"" + std::u16string(name) + u"\"," + (nullable ? u"1" : u"0") +
                          u",\r\n{1,\r\n";
    text += type;
    text += u"\r\n},\"\",0}";
    return text;
}

/// Тип ресурса в `DBSCHEMA`: число, расширенное на шесть разрядов.
std::u16string accountingTotalsSchemaType(const AttributeResult& attribute) {
    return u"{\"N\"," + numberText(attribute.digits + 6) + u"," +
           numberText(attribute.fraction) + u",\"\",0}";
}

/// Тип ссылки на счёт: `{"R",0,0,"Acc54",3}`.
std::u16string accountingAccountSchemaType(std::u16string_view accountTable) {
    return u"{\"R\",0,0,\"" + std::u16string(accountTable) + u"\",3}";
}

/// Элемент измерения или ресурса описателя.  Ядро то же, что у регистра
/// накопления (замер ADR-0119), хвост ядра — `2,0` (замер ADR-0121).
std::u16string accountingRegisterFieldItem(const InformationRegisterFieldDraft& field) {
    std::vector<std::u16string> typeUuids;
    if (field.attributeKind == AttributeKind::Reference) {
        if (field.referenceTypeUuid.empty()) {
            return {};
        }
        typeUuids.push_back(field.referenceTypeUuid);
    }
    const std::u16string pattern =
        attributePattern(field.attributeKind, field.length, field.digits, field.fraction,
                         typeUuids);
    const bool resource = field.kind == InformationRegisterFieldKind::Resource;
    std::u16string core = u"{27,\r\n{2,\r\n{3,\r\n{1,0,";
    core += field.uuid.empty() ? v8::base::Guid::generate().toString() : field.uuid;
    core += u"},";
    core += quoteString(field.name);
    core += u",\r\n";
    core += localizedList(field.synonym);
    core += u",";
    core += quoteString(field.comment);
    core += u",0,0,";
    core += kAccountingFieldLabel;
    core += u",0},\r\n{\"Pattern\",\r\n";
    core += pattern;
    core += u"\r\n}\r\n},0,\r\n{0},\r\n{0},";
    core += resource ? u"1" : u"0";
    core += u",\"\",0,\r\n{\"U\"},\r\n{\"U\"},0,";
    core += kAccountingFieldLabel;
    core += u",2,0,\r\n{5006,0},\r\n{3,0,0},\r\n{0,0},0,\r\n{0},\r\n{\"S\",\"\"},0,0,0}";
    if (resource) {
        return u"{2," + core + u",1," + kAccountingFieldLabel + u"," + kAccountingFieldLabel +
               u",1}";
    }
    return u"{6," + core + u",1," + kAccountingFieldLabel + u",1,0,1}";
}

/// Один индекс физической таблицы: имя, ключи в тексте дескриптора, длина
/// ключа в байтах, уникальность и представление в `DBSCHEMA`.
struct AccountingIndexSpec {
    std::u16string name;
    std::vector<std::u16string> keys;
    std::uint32_t keyLength = 0;
    bool unique = true;
    std::u16string schemaName;
    std::u16string schemaHead;   ///< «1» — главный индекс, иначе «0»
    std::vector<std::u16string> schemaKeys;
    std::u16string schemaFlags;  ///< три числа после ключей
};

/// Ключевое поле в тексте дескриптора: ширина подсказывается только у ссылки
/// (16) и строки (длина в символах), у остальных — 0.
std::u16string accountingKeyText(const std::u16string& fieldName, const std::u16string& width) {
    return u"{\"" + fieldName + u"\"," + width + u"}";
}

/// Ключевое поле измерения/ресурса в тексте дескриптора.
std::u16string accountingDimensionKeyText(
    const std::pair<std::uint32_t, AttributeResult>& field) {
    const std::u16string name = attributeFieldName(field.first, field.second.kind);
    if (field.second.kind == AttributeKind::Reference) {
        return accountingKeyText(name, u"16");
    }
    if (field.second.kind == AttributeKind::String) {
        return accountingKeyText(name, numberText(field.second.length));
    }
    return accountingKeyText(name, u"0");
}

/// Ключевые поля хвоста индексов движений: период, корректировка периода,
/// регистратор и номер строки.
std::vector<std::u16string> accountingMovementTailKeys(std::uint32_t periodAdjustmentLength) {
    std::vector<std::u16string> keys;
    keys.push_back(u"{\"_PERIOD\",0}");
    if (periodAdjustmentLength != 0) {
        keys.push_back(u"{\"_PERIODADJUSTMENT\",0}");
    }
    keys.push_back(u"{\"_RECORDERRREF\",16}");
    keys.push_back(u"{\"_LINENO\",0}");
    return keys;
}

/// Логические имена того же хвоста.
std::vector<std::u16string> accountingMovementTailSchemaKeys(
    std::uint32_t periodAdjustmentLength) {
    std::vector<std::u16string> keys;
    keys.push_back(u"Period");
    if (periodAdjustmentLength != 0) {
        keys.push_back(u"PeriodAdjustment");
    }
    keys.push_back(u"Recorder");
    keys.push_back(u"LineNo");
    return keys;
}

/// Длина хвоста индексов движений: дата 7, корректировка 1, регистратор 16,
/// номер строки 5.
std::uint32_t accountingMovementTailLength(std::uint32_t periodAdjustmentLength) {
    return 7 + (periodAdjustmentLength != 0 ? 1 : 0) + 16 + 5;
}

/// Индексы таблицы движений: уникальные `_1` (период), `_2` (регистратор),
/// `_3` (счёт и измерения) и по индексу на измерение; при корреспонденции
/// добавляется индекс по счёту кредита.
std::vector<AccountingIndexSpec> accountingMovementIndexes(
    const std::u16string& table, bool correspondence, std::uint32_t periodAdjustmentLength,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& dimensions) {
    const std::u16string upper = accountingUpper(table);
    const std::uint32_t tailLength = accountingMovementTailLength(periodAdjustmentLength);
    std::vector<AccountingIndexSpec> indexes;
    {
        AccountingIndexSpec spec;
        spec.name = upper + u"_1";
        spec.keys = accountingMovementTailKeys(periodAdjustmentLength);
        spec.keyLength = tailLength;
        spec.schemaName = u"ByPeriod";
        spec.schemaHead = u"1";
        spec.schemaKeys = accountingMovementTailSchemaKeys(periodAdjustmentLength);
        spec.schemaFlags = u"1,0,0";
        indexes.push_back(std::move(spec));
    }
    {
        AccountingIndexSpec spec;
        spec.name = upper + u"_2";
        spec.keys = {u"{\"_RECORDERRREF\",16}", u"{\"_LINENO\",0}"};
        spec.keyLength = 21;
        spec.schemaName = u"ByRecorder";
        spec.schemaHead = u"1";
        spec.schemaKeys = {u"Recorder", u"LineNo"};
        spec.schemaFlags = u"0,1,0";
        indexes.push_back(std::move(spec));
    }
    const auto accountKeys = [&](const std::u16string& accountField,
                                 const std::u16string& accountSchemaName) {
        AccountingIndexSpec spec;
        spec.keys.push_back(accountingKeyText(accountField, u"16"));
        spec.schemaKeys.push_back(accountSchemaName);
        std::uint32_t length = 16;
        for (const auto& field : dimensions) {
            spec.keys.push_back(accountingDimensionKeyText(field));
            spec.schemaKeys.push_back(u"Fld" + numberText(field.first));
            length += accountingFieldKeyWidth(field.second);
        }
        for (const std::u16string& key : accountingMovementTailKeys(periodAdjustmentLength)) {
            spec.keys.push_back(key);
        }
        for (const std::u16string& key : accountingMovementTailSchemaKeys(periodAdjustmentLength)) {
            spec.schemaKeys.push_back(key);
        }
        spec.keyLength = length + tailLength;
        spec.schemaHead = u"1";
        spec.schemaFlags = u"0,0,0";
        return spec;
    };
    {
        AccountingIndexSpec spec =
            accountKeys(correspondence ? u"_ACCOUNTDTRREF" : u"_ACCOUNTRREF",
                        correspondence ? u"AccountDt" : u"Account");
        spec.name = upper + u"_3";
        spec.schemaName = correspondence ? u"ByAccountDt" : u"ByAccount";
        indexes.push_back(std::move(spec));
    }
    if (correspondence) {
        AccountingIndexSpec spec = accountKeys(u"_ACCOUNTCTRREF", u"AccountCt");
        spec.name = upper + u"_4";
        spec.schemaName = u"ByAccountCt";
        indexes.push_back(std::move(spec));
    }
    std::size_t position = correspondence ? 5 : 4;
    for (const auto& field : dimensions) {
        AccountingIndexSpec spec;
        spec.name = upper + u"_" + numberText(static_cast<std::uint32_t>(position++));
        spec.keys.push_back(accountingDimensionKeyText(field));
        spec.schemaKeys.push_back(u"Fld" + numberText(field.first));
        for (const std::u16string& key : accountingMovementTailKeys(periodAdjustmentLength)) {
            spec.keys.push_back(key);
        }
        for (const std::u16string& key : accountingMovementTailSchemaKeys(periodAdjustmentLength)) {
            spec.schemaKeys.push_back(key);
        }
        spec.keyLength = accountingFieldKeyWidth(field.second) + tailLength;
        spec.schemaName = u"ByDim" + numberText(field.first);
        spec.schemaHead = u"1";
        spec.schemaFlags = u"0,0,0";
        indexes.push_back(std::move(spec));
    }
    return indexes;
}

/// Дескриптор физической таблицы: поля, индексы и служебные узлы.
std::u16string accountingTableDescriptor(const std::u16string& table,
                                         const std::vector<std::u16string>& fields,
                                         const std::vector<AccountingIndexSpec>& indexes) {
    const std::u16string crlf = u"\n";
    std::u16string fieldsText;
    for (const std::u16string& line : fields) {
        if (!fieldsText.empty()) {
            fieldsText += u"," + crlf;
        }
        fieldsText += line;
    }
    std::u16string indexesText;
    for (const AccountingIndexSpec& index : indexes) {
        if (!indexesText.empty()) {
            indexesText += u"," + crlf;
        }
        indexesText += u"{\"" + index.name + u"\"," + (index.unique ? u"1" : u"0") + u"," + crlf;
        for (std::size_t i = 0; i < index.keys.size(); ++i) {
            if (i != 0) {
                indexesText += u"," + crlf;
            }
            indexesText += index.keys[i];
        }
        indexesText += crlf + u"}";
    }
    std::u16string text;
    text += u"{\"" + table + u"\",0," + crlf;
    text += u"{\"Fields\"," + crlf;
    text += fieldsText + crlf;
    text += u"}," + crlf;
    text += u"{\"Indexes\"," + crlf;
    if (!indexesText.empty()) {
        text += indexesText + crlf;
    }
    text += u"}," + crlf;
    text += u"{\"Recordlock\",\"0\"}," + crlf;
    text += u"{\"Files\",0,0,0}" + crlf;
    text += u"}";
    return text;
}

/// Поля таблицы движений.
std::vector<std::u16string> accountingMovementFields(
    const AccountingRegisterSettings& settings,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& dimensions,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& resources) {
    std::vector<std::u16string> fields;
    fields.push_back(u"{\"_PERIOD\",\"DT\",0,0,0,\"CS\"}");
    if (settings.periodAdjustmentLength != 0) {
        fields.push_back(u"{\"_PERIODADJUSTMENT\",\"N\",0,1,0,\"CS\"}");
    }
    fields.push_back(u"{\"_RECORDERRREF\",\"B\",0,16,0,\"CS\"}");
    fields.push_back(u"{\"_LINENO\",\"N\",0,9,0,\"CS\"}");
    fields.push_back(u"{\"_ACTIVE\",\"L\",0,0,0,\"CS\"}");
    if (settings.correspondence) {
        fields.push_back(u"{\"_ACCOUNTDTRREF\",\"B\",0,16,0,\"CS\"}");
        fields.push_back(u"{\"_ACCOUNTCTRREF\",\"B\",0,16,0,\"CS\"}");
    } else {
        fields.push_back(u"{\"_CORRESPOND\",\"N\",0,1,0,\"CS\"}");
        fields.push_back(u"{\"_ACCOUNTRREF\",\"B\",0,16,0,\"CS\"}");
    }
    for (const auto& field : dimensions) {
        fields.push_back(accountingMovementFieldLine(field.first, field.second));
    }
    for (const auto& field : resources) {
        fields.push_back(accountingMovementFieldLine(field.first, field.second));
    }
    return fields;
}

/// Поля таблицы итогов по счетам: счёт, период, измерения и по четыре
/// числовых поля на ресурс; при разделении итогов — `_SPLITTER`.
std::vector<std::u16string> accountingTotalsFields(
    const AccountingRegisterSettings& settings,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& dimensions,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& resources) {
    std::vector<std::u16string> fields;
    fields.push_back(u"{\"_ACCOUNTRREF\",\"B\",0,16,0,\"CS\"}");
    fields.push_back(u"{\"_PERIOD\",\"DT\",0,0,0,\"CS\"}");
    for (const auto& field : dimensions) {
        fields.push_back(accountingMovementFieldLine(field.first, field.second));
    }
    for (const auto& [fieldNumber, attribute] : resources) {
        fields.push_back(accountingTotalsFieldLine(accountingTotalsFieldName(fieldNumber),
                                                   attribute));
        fields.push_back(
            accountingTotalsFieldLine(u"_TURNOVERDT" + numberText(fieldNumber), attribute));
        fields.push_back(
            accountingTotalsFieldLine(u"_TURNOVERCT" + numberText(fieldNumber), attribute));
        fields.push_back(
            accountingTotalsFieldLine(u"_TURNOVER" + numberText(fieldNumber), attribute));
    }
    if (settings.totalsSplitting) {
        fields.push_back(u"{\"_SPLITTER\",\"N\",0,10,0,\"CS\"}");
    }
    return fields;
}

/// Индекс таблицы итогов по счетам: счёт, период, измерения, разделитель.
std::vector<AccountingIndexSpec> accountingTotalsIndexes(
    const std::u16string& table, const AccountingRegisterSettings& settings,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& dimensions) {
    AccountingIndexSpec spec;
    spec.name = accountingUpper(table) + u"_1";
    spec.keys.push_back(u"{\"_ACCOUNTRREF\",16}");
    spec.schemaKeys.push_back(u"Account");
    spec.keys.push_back(u"{\"_PERIOD\",0}");
    spec.schemaKeys.push_back(u"Period");
    std::uint32_t length = 16 + 7;
    for (const auto& field : dimensions) {
        spec.keys.push_back(accountingDimensionKeyText(field));
        spec.schemaKeys.push_back(u"Fld" + numberText(field.first));
        length += accountingFieldKeyWidth(field.second);
    }
    if (settings.totalsSplitting) {
        spec.keys.push_back(u"{\"_SPLITTER\",0}");
        spec.schemaKeys.push_back(u"Splitter");
        length += 6;
    }
    spec.keyLength = length;
    spec.schemaName = u"ByPeriod";
    spec.schemaHead = u"1";
    spec.schemaFlags = u"1,0,0";
    return {spec};
}

/// Поля таблицы итогов по корреспонденциям.
std::vector<std::u16string> accountingCorrFields(
    const AccountingRegisterSettings& settings,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& dimensions,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& resources) {
    std::vector<std::u16string> fields;
    fields.push_back(u"{\"_PERIOD\",\"DT\",0,0,0,\"CS\"}");
    fields.push_back(u"{\"_ACCOUNTDTRREF\",\"B\",0,16,0,\"CS\"}");
    fields.push_back(u"{\"_ACCOUNTCTRREF\",\"B\",0,16,0,\"CS\"}");
    for (const auto& field : dimensions) {
        fields.push_back(accountingMovementFieldLine(field.first, field.second));
    }
    for (const auto& [fieldNumber, attribute] : resources) {
        fields.push_back(
            accountingTotalsFieldLine(accountingTotalsFieldName(fieldNumber), attribute));
    }
    if (settings.totalsSplitting) {
        fields.push_back(u"{\"_SPLITTER\",\"N\",0,10,0,\"CS\"}");
    }
    return fields;
}

/// Индексы таблицы итогов по корреспонденциям: по дебету, по кредиту и
/// неуникальный по периоду (замер: `_1`, `_2` уникальные, `_3` — нет).
std::vector<AccountingIndexSpec> accountingCorrIndexes(
    const std::u16string& table, const AccountingRegisterSettings& settings,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& dimensions) {
    const std::u16string upper = accountingUpper(table);
    const auto debitCredit = [&](bool debitFirst) {
        AccountingIndexSpec spec;
        spec.keys.push_back(u"{\"_PERIOD\",0}");
        spec.schemaKeys.push_back(u"Period");
        spec.keys.push_back(
            accountingKeyText(debitFirst ? u"_ACCOUNTDTRREF" : u"_ACCOUNTCTRREF", u"16"));
        spec.schemaKeys.push_back(debitFirst ? u"AccountDt" : u"AccountCt");
        spec.keys.push_back(
            accountingKeyText(debitFirst ? u"_ACCOUNTCTRREF" : u"_ACCOUNTDTRREF", u"16"));
        spec.schemaKeys.push_back(debitFirst ? u"AccountCt" : u"AccountDt");
        std::uint32_t length = 7 + 16 + 16;
        for (const auto& field : dimensions) {
            spec.keys.push_back(accountingDimensionKeyText(field));
            spec.schemaKeys.push_back(u"Fld" + numberText(field.first));
            length += accountingFieldKeyWidth(field.second);
        }
        if (settings.totalsSplitting) {
            spec.keys.push_back(u"{\"_SPLITTER\",0}");
            spec.schemaKeys.push_back(u"Splitter");
            length += 6;
        }
        spec.keyLength = length;
        spec.unique = true;
        spec.schemaHead = u"1";
        spec.schemaFlags = u"0,0,0";
        return spec;
    };
    std::vector<AccountingIndexSpec> indexes;
    {
        AccountingIndexSpec spec = debitCredit(true);
        spec.name = upper + u"_1";
        spec.schemaName = u"ByDt";
        indexes.push_back(std::move(spec));
    }
    {
        AccountingIndexSpec spec = debitCredit(false);
        spec.name = upper + u"_2";
        spec.schemaName = u"ByCt";
        indexes.push_back(std::move(spec));
    }
    {
        AccountingIndexSpec spec;
        spec.name = upper + u"_3";
        spec.keys = {u"{\"_PERIOD\",0}"};
        spec.schemaKeys = {u"Period"};
        spec.keyLength = 7;
        spec.unique = false;
        spec.schemaName = u"ByPeriod";
        spec.schemaHead = u"0";
        spec.schemaFlags = u"1,0,0";
        indexes.push_back(std::move(spec));
    }
    return indexes;
}

/// Поля таблицы опций: девять стандартных полей.
std::vector<std::u16string> accountingOptionsFields() {
    return {
        u"{\"_REGID\",\"B\",0,16,0,\"CS\"}",
        u"{\"_PERIOD\",\"DT\",0,0,0,\"CS\"}",
        u"{\"_ACTUALPERIOD\",\"L\",0,0,0,\"CS\"}",
        u"{\"_PERIODICITY\",\"N\",0,2,0,\"CS\"}",
        u"{\"_REPETITIONFACTOR\",\"N\",0,2,0,\"CS\"}",
        u"{\"_USETOTALS\",\"N\",0,1,0,\"CS\"}",
        u"{\"_MINPERIOD\",\"DT\",0,0,0,\"CS\"}",
        u"{\"_USESPLITTER\",\"L\",0,0,0,\"CS\"}",
        u"{\"_MINCALCULATEDPERIOD\",\"DT\",0,0,0,\"CS\"}",
    };
}

/// Единственный индекс таблицы опций — уникальный по `_REGID`.
std::vector<AccountingIndexSpec> accountingOptionsIndexes(const std::u16string& table) {
    AccountingIndexSpec spec;
    spec.name = accountingUpper(table) + u"_1";
    spec.keys = {u"{\"_REGID\",16}"};
    spec.keyLength = 16;
    spec.schemaName = u"ByRegID";
    spec.schemaHead = u"1";
    spec.schemaKeys = {u"RegID"};
    spec.schemaFlags = u"1,0,0";
    return {spec};
}

/// Запись `DBSCHEMA`: имя таблицы, номер, поля и индексы.
std::u16string accountingSchemaEntry(const std::u16string& schemaName, std::uint32_t number,
                                     const std::vector<std::u16string>& fields,
                                     const std::vector<AccountingIndexSpec>& indexes) {
    const std::u16string crlf = u"\r\n";
    std::u16string text = u"{\"" + schemaName + u"\",\"N\"," + numberText(number) + u",\"\"," +
                          crlf;
    text += u"{" + numberText(static_cast<std::uint32_t>(fields.size())) + u"," + crlf;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (i != 0) {
            text += u"," + crlf;
        }
        text += fields[i];
    }
    text += u"}," + crlf;
    text += u"{0}," + crlf;
    text += u"{" + numberText(static_cast<std::uint32_t>(indexes.size())) + u"," + crlf;
    for (std::size_t i = 0; i < indexes.size(); ++i) {
        if (i != 0) {
            text += u"," + crlf;
        }
        const AccountingIndexSpec& index = indexes[i];
        text += u"{\"" + index.schemaName + u"\"," + index.schemaHead + u"," + crlf;
        text += u"{" + numberText(static_cast<std::uint32_t>(index.schemaKeys.size())) + u",";
        for (std::size_t k = 0; k < index.schemaKeys.size(); ++k) {
            if (k != 0) {
                text += u",";
            }
            text += crlf + u"\"" + index.schemaKeys[k] + u"\"";
        }
        text += crlf + u"}," + index.schemaFlags + u"," + crlf;
        text += u"{0},0,0}";
    }
    text += crlf + u"},1,\"S\"," + crlf;
    text += u"{0}," + crlf;
    text += u"{0},\"\",0,0}";
    return text;
}

/// Дописывает в `DBNames` строки таблиц и полей регистра.  Порядок и номера
/// повторяют платформу: движения, поля, индексы измерений, итоги, обороты,
/// корреспонденции, опции (замер ADR-0121).
bool appendAccountingRegisterToDbNames(
    DatabaseEditor& editor, std::u16string& dbNamesText, std::uint32_t dbNamesRecord,
    const std::u16string& uuid, std::uint32_t table,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& dimensions,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& resources,
    std::uint32_t totalsTable, bool correspondence, std::uint32_t corrTable,
    std::uint32_t optionsTable, const std::vector<std::uint32_t>& byDimNumbers,
    const std::vector<std::uint32_t>& turnoverNumbers, std::u16string* error) {
    std::vector<std::u16string> rendered;
    rendered.push_back(buildDbNamesEntry(uuid, u"AccRg", table));
    for (const auto& [fieldNumber, attribute] : dimensions) {
        rendered.push_back(buildDbNamesEntry(attribute.uuid, u"Fld", fieldNumber));
    }
    for (const auto& [fieldNumber, attribute] : resources) {
        rendered.push_back(buildDbNamesEntry(attribute.uuid, u"Fld", fieldNumber));
    }
    for (std::size_t i = 0; i < dimensions.size(); ++i) {
        rendered.push_back(
            buildDbNamesEntry(dimensions[i].second.uuid, u"ByDim", byDimNumbers[i]));
    }
    rendered.push_back(buildDbNamesEntry(uuid, u"AccRgAT0", totalsTable));
    for (std::size_t i = 0; i < resources.size(); ++i) {
        const std::u16string& resourceUuid = resources[i].second.uuid;
        const std::uint32_t base = turnoverNumbers[i * 3];
        rendered.push_back(buildDbNamesEntry(resourceUuid, u"TurnoverDt", base));
        rendered.push_back(buildDbNamesEntry(resourceUuid, u"TurnoverCt", base + 1));
        rendered.push_back(buildDbNamesEntry(resourceUuid, u"Turnover", base + 2));
    }
    if (correspondence) {
        rendered.push_back(buildDbNamesEntry(uuid, u"AccRgCT", corrTable));
    }
    rendered.push_back(buildDbNamesEntry(uuid, u"AccRgOpt", optionsTable));
    for (const std::u16string& entry : rendered) {
        ListBounds bounds;
        if (!findTwoLevelList(dbNamesText, bounds, error)) {
            return false;
        }
        const std::uint64_t outer = counterAt(dbNamesText, bounds.outerStart) + 1;
        const std::uint64_t inner = counterAt(dbNamesText, bounds.innerStart) + 1;
        dbNamesText = appendListItem(dbNamesText, bounds, outer, inner, entry);
    }
    const std::vector<std::uint8_t> bytes = encodePayload(dbNamesText);
    return editor.setBlob(kParamsTable, dbNamesRecord, u"BINARYDATA",
                          v8::storage::deflateStored(bytes), error);
}

/// Логические поля таблицы движений (`DBSCHEMA`).
std::vector<std::u16string> accountingMovementSchemaFields(
    const AccountingRegisterSettings& settings, const std::u16string& recorderTable,
    const std::u16string& accountTable,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& dimensions,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& resources) {
    std::vector<std::u16string> fields;
    fields.push_back(accountingSchemaField(u"Period", u"{\"T\",0,0,\"\",0}", false));
    if (settings.periodAdjustmentLength != 0) {
        fields.push_back(accountingSchemaField(u"PeriodAdjustment", u"{\"N\",1,0,\"\",0}", false));
    }
    fields.push_back(accountingSchemaField(
        u"Recorder", u"{\"R\",0,0,\"" + recorderTable + u"\",3}", false));
    fields.push_back(accountingSchemaField(u"LineNo", u"{\"N\",9,0,\"\",0}", false));
    fields.push_back(accountingSchemaField(u"Active", u"{\"L\",0,0,\"\",0}", false));
    if (settings.correspondence) {
        fields.push_back(
            accountingSchemaField(u"AccountDt", accountingAccountSchemaType(accountTable), false));
        fields.push_back(
            accountingSchemaField(u"AccountCt", accountingAccountSchemaType(accountTable), false));
    } else {
        fields.push_back(accountingSchemaField(u"Correspond", u"{\"N\",1,0,\"\",0}", false));
        fields.push_back(
            accountingSchemaField(u"Account", accountingAccountSchemaType(accountTable), false));
    }
    for (const auto& [fieldNumber, attribute] : dimensions) {
        fields.push_back(accountingSchemaField(u"Fld" + numberText(fieldNumber),
                                               informationRegisterSchemaType(attribute), false));
    }
    for (const auto& [fieldNumber, attribute] : resources) {
        fields.push_back(accountingSchemaField(u"Fld" + numberText(fieldNumber),
                                               informationRegisterSchemaType(attribute), false));
    }
    return fields;
}

/// Логические поля таблицы итогов по счетам.
std::vector<std::u16string> accountingTotalsSchemaFields(
    const AccountingRegisterSettings& settings, const std::u16string& accountTable,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& dimensions,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& resources) {
    std::vector<std::u16string> fields;
    fields.push_back(
        accountingSchemaField(u"Account", accountingAccountSchemaType(accountTable), false));
    fields.push_back(accountingSchemaField(u"Period", u"{\"T\",0,0,\"\",0}", false));
    for (const auto& [fieldNumber, attribute] : dimensions) {
        fields.push_back(accountingSchemaField(u"Fld" + numberText(fieldNumber),
                                               informationRegisterSchemaType(attribute), false));
    }
    for (const auto& [fieldNumber, attribute] : resources) {
        fields.push_back(accountingSchemaField(u"Fld" + numberText(fieldNumber),
                                               accountingTotalsSchemaType(attribute), true));
        fields.push_back(accountingSchemaField(u"TurnoverDt" + numberText(fieldNumber),
                                               accountingTotalsSchemaType(attribute), true));
        fields.push_back(accountingSchemaField(u"TurnoverCt" + numberText(fieldNumber),
                                               accountingTotalsSchemaType(attribute), true));
        fields.push_back(accountingSchemaField(u"Turnover" + numberText(fieldNumber),
                                               accountingTotalsSchemaType(attribute), true));
    }
    if (settings.totalsSplitting) {
        fields.push_back(accountingSchemaField(u"Splitter", u"{\"N\",10,0,\"\",0}", false));
    }
    return fields;
}

/// Логические поля таблицы итогов по корреспонденциям.
std::vector<std::u16string> accountingCorrSchemaFields(
    const AccountingRegisterSettings& settings, const std::u16string& accountTable,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& dimensions,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& resources) {
    std::vector<std::u16string> fields;
    fields.push_back(accountingSchemaField(u"Period", u"{\"T\",0,0,\"\",0}", false));
    fields.push_back(
        accountingSchemaField(u"AccountDt", accountingAccountSchemaType(accountTable), false));
    fields.push_back(
        accountingSchemaField(u"AccountCt", accountingAccountSchemaType(accountTable), false));
    for (const auto& [fieldNumber, attribute] : dimensions) {
        fields.push_back(accountingSchemaField(u"Fld" + numberText(fieldNumber),
                                               informationRegisterSchemaType(attribute), false));
    }
    for (const auto& [fieldNumber, attribute] : resources) {
        fields.push_back(accountingSchemaField(u"Fld" + numberText(fieldNumber),
                                               accountingTotalsSchemaType(attribute), true));
    }
    if (settings.totalsSplitting) {
        fields.push_back(accountingSchemaField(u"Splitter", u"{\"N\",10,0,\"\",0}", false));
    }
    return fields;
}

/// Логические поля таблицы опций.
std::vector<std::u16string> accountingOptionsSchemaFields() {
    return {
        accountingSchemaField(u"RegID", u"{\"B\",16,0,\"\",0}", false),
        accountingSchemaField(u"Period", u"{\"T\",0,0,\"\",0}", false),
        accountingSchemaField(u"ActualPeriod", u"{\"L\",0,0,\"\",0}", false),
        accountingSchemaField(u"Periodicity", u"{\"N\",2,0,\"\",0}", false),
        accountingSchemaField(u"RepetitionFactor", u"{\"N\",2,0,\"\",0}", false),
        accountingSchemaField(u"UseTotals", u"{\"N\",1,0,\"\",0}", false),
        accountingSchemaField(u"MinPeriod", u"{\"T\",0,0,\"\",0}", false),
        accountingSchemaField(u"UseSplitter", u"{\"L\",0,0,\"\",0}", false),
        accountingSchemaField(u"MinCalculatedPeriod", u"{\"T\",0,0,\"\",0}", false),
    };
}

} // namespace

/// Заменяет пустые коллекции измерениями и ресурсами в описателе.
bool replaceAccountingRegisterFields(
    std::u16string* descriptorText,
    const std::vector<AccountingRegisterFieldDraft>& fields, std::u16string* error) {
    if (descriptorText == nullptr) {
        setError(error, u"Не передан описатель регистра бухгалтерии");
        return false;
    }
    std::vector<std::u16string> dimensions;
    std::vector<std::u16string> resources;
    for (const AccountingRegisterFieldDraft& field : fields) {
        std::u16string item = accountingRegisterFieldItem(field);
        if (item.empty()) {
            setError(error, u"Не удалось построить поле регистра бухгалтерии «" + field.name +
                                u"»");
            return false;
        }
        if (field.kind == InformationRegisterFieldKind::Dimension) {
            dimensions.push_back(std::move(item));
        } else {
            resources.push_back(std::move(item));
        }
    }
    if (!replaceInformationRegisterCollection(descriptorText,
                                              kAccountingRegisterDimensionCollection,
                                              dimensions, error)) {
        return false;
    }
    return replaceInformationRegisterCollection(descriptorText,
                                                kAccountingRegisterResourceCollection,
                                                resources, error);
}

/// Читает измерения и ресурсы из описателя регистра бухгалтерии.
bool parseAccountingRegisterFields(std::u16string_view descriptorText,
                                   std::vector<AccountingRegisterFieldInfo>* fields,
                                   std::u16string* error) {
    if (fields == nullptr) {
        setError(error, u"Не передан список полей регистра бухгалтерии");
        return false;
    }
    fields->clear();
    cf::TextNode root;
    if (!cf::parseText(descriptorText, root, nullptr) || !root.isList()) {
        setError(error, u"Описатель регистра бухгалтерии не разобран");
        return false;
    }
    const auto parseCollection = [&](std::u16string_view uuid,
                                     InformationRegisterFieldKind kind) {
        for (const cf::TextNode& collection : root.children) {
            if (!collection.isList() || collection.children.size() < 3 ||
                collection.children[0].scalar() != uuid) {
                continue;
            }
            for (std::size_t i = 2; i < collection.children.size(); ++i) {
                const cf::TextNode& wrapped = collection.children[i];
                if (!wrapped.isList() || wrapped.children.empty() ||
                    !wrapped.children[0].isList()) {
                    continue;
                }
                const cf::TextNode& item = wrapped.children[0];
                if (!item.isList() || item.children.size() < 2 ||
                    !item.children[1].isList()) {
                    continue;
                }
                const cf::TextNode& core = item.children[1];
                if (core.children.size() < 2 || !core.children[1].isList()) {
                    continue;
                }
                const cf::TextNode& block = core.children[1];
                if (block.children.size() < 3 || !block.children[1].isList()) {
                    continue;
                }
                const cf::TextNode& inner = block.children[1];
                if (inner.children.size() < 5 || !inner.children[1].isList() ||
                    inner.children[1].children.size() < 3) {
                    continue;
                }
                InformationRegisterFieldInfo info;
                info.kind = kind;
                info.uuid = inner.children[1].children[2].scalar();
                info.name = inner.children[2].scalar();
                if (inner.children[3].isList()) {
                    for (const cf::TextNode& part : inner.children[3].children) {
                        if (part.isString() && part.value != u"ru") {
                            info.synonym = part.value;
                        } else if (part.isList() && part.children.size() >= 3 &&
                                   part.children[1].scalar() == u"ru") {
                            info.synonym = part.children[2].scalar();
                        }
                    }
                }
                info.comment = inner.children[4].scalar();
                const cf::TextNode& pattern = block.children[2];
                if (pattern.isList() && pattern.children.size() >= 2) {
                    const cf::TextNode& type = pattern.children[1];
                    const std::u16string typeKind =
                        type.isList() && !type.children.empty() ? type.children[0].scalar()
                                                                : std::u16string();
                    if (typeKind == u"N" && type.children.size() >= 3) {
                        info.attributeKind = AttributeKind::Number;
                        info.digits = static_cast<std::uint32_t>(type.children[1].toInteger());
                        info.fraction = static_cast<std::uint32_t>(type.children[2].toInteger());
                    } else if (typeKind == u"D" || typeKind == u"T") {
                        info.attributeKind = AttributeKind::Date;
                    } else if (typeKind == u"B") {
                        info.attributeKind = AttributeKind::Boolean;
                    } else if (typeKind == u"#") {
                        info.attributeKind = AttributeKind::Reference;
                        if (type.children.size() >= 2) {
                            info.referenceTypeUuid = type.children[1].scalar();
                        }
                    } else {
                        info.attributeKind = AttributeKind::String;
                        info.length = type.children.size() >= 2
                                          ? static_cast<std::uint32_t>(type.children[1].toInteger())
                                          : 0;
                    }
                }
                info.typeText = attributeTypeText(info.attributeKind, info.length, info.digits,
                                                  info.fraction);
                fields->push_back(std::move(info));
            }
        }
    };
    parseCollection(kAccountingRegisterDimensionCollection,
                    InformationRegisterFieldKind::Dimension);
    parseCollection(kAccountingRegisterResourceCollection,
                    InformationRegisterFieldKind::Resource);
    return true;
}

/// Настройки регистра из заголовка описателя.  При нулевой длине корректировки
/// периода заголовок на один элемент короче (замер ADR-0121).
bool parseAccountingRegisterSettings(std::u16string_view descriptorText,
                                     AccountingRegisterSettings* settings,
                                     std::u16string* error) {
    if (settings == nullptr) {
        setError(error, u"Не переданы настройки регистра бухгалтерии");
        return false;
    }
    cf::TextNode root;
    cf::TextError parseError;
    if (!cf::parseText(descriptorText, root, &parseError) || !root.isList() ||
        root.children.size() < 2 || !root.children[1].isList()) {
        if (parseError.isValid()) {
            setError(error, u"Описатель регистра бухгалтерии не разобран: " +
                                parseError.toString());
            return false;
        }
        setError(error, u"Описатель регистра бухгалтерии не разобран");
        return false;
    }
    const cf::TextNode& header = root.children[1];
    if (header.children.size() != 30 && header.children.size() != 31) {
        setError(error, u"Заголовок регистра бухгалтерии не разобран");
        return false;
    }
    const std::size_t shift = header.children.size() == 30 ? 1 : 0;
    settings->chartUuid = header.children[19 - shift].scalar();
    settings->correspondence = header.children[21 - shift].scalar() == u"1";
    settings->managedLocks = header.children[22 - shift].scalar() == u"1";
    settings->fullTextSearch = header.children[23 - shift].scalar() == u"1";
    settings->totalsSplitting = header.children[24 - shift].scalar() == u"1";
    settings->periodAdjustmentLength =
        static_cast<std::uint32_t>(header.children[30 - shift].toInteger());
    return true;
}

/// Создаёт таблицы регистра бухгалтерии вместе с `DBSCHEMA` и `DBNames`.
bool createAccountingRegisterTables(
    DatabaseEditor& editor, const std::u16string& objectUuid,
    const std::vector<AccountingRegisterFieldDraft>& fields,
    const AccountingRegisterSettings& settings, const std::u16string& chartUuid,
    const std::u16string& recorderUuid, std::uint32_t* tableNumber, std::u16string* error) {
    if (fields.empty()) {
        setError(error, u"Регистр бухгалтерии без ресурсов платформа не принимает: "
                        u"добавьте хотя бы один ресурс");
        return false;
    }
    if (recorderUuid.empty()) {
        setError(error, u"Регистр бухгалтерии без документа-регистратора платформа не "
                        u"принимает: укажите документ");
        return false;
    }
    if (chartUuid.empty()) {
        setError(error, u"У регистра бухгалтерии не указан план счетов");
        return false;
    }
    std::u16string dbNamesText;
    std::uint32_t dbNamesRecord = 0;
    if (!readDbNames(editor, dbNamesText, dbNamesRecord, error)) {
        return false;
    }
    std::u16string recorderTable;
    if (!accumulationRecorderTable(dbNamesText, recorderUuid, &recorderTable, error)) {
        return false;
    }
    std::u16string chartKind;
    std::uint32_t chartNumber = 0;
    if (!findDbNamesEntry(dbNamesText, chartUuid, &chartKind, &chartNumber)) {
        setError(error, u"У плана счетов нет таблицы в DBNames");
        return false;
    }
    const std::u16string accountTable = chartKind + numberText(chartNumber);
    ListBounds bounds;
    if (!findTwoLevelList(dbNamesText, bounds, error)) {
        return false;
    }
    const auto table = static_cast<std::uint32_t>(counterAt(dbNamesText, bounds.outerStart) + 1);
    const std::u16string tableName = accountingRegisterTableName(table);
    if (editor.findTable(tableName) != nullptr) {
        setError(error, u"Таблица " + tableName + u" уже есть в базе");
        return false;
    }
    std::vector<std::pair<std::uint32_t, AttributeResult>> dimensions;
    std::vector<std::pair<std::uint32_t, AttributeResult>> resources;
    for (const AccountingRegisterFieldDraft& field : fields) {
        AttributeResult attribute;
        attribute.uuid = field.uuid.empty() ? v8::base::Guid::generate().toString() : field.uuid;
        attribute.name = field.name;
        attribute.synonym = field.synonym;
        attribute.comment = field.comment;
        attribute.kind = field.attributeKind;
        attribute.length = field.length;
        attribute.digits = field.digits;
        attribute.fraction = field.fraction;
        attribute.typeText = attributeTypeText(attribute.kind, attribute.length, attribute.digits,
                                               attribute.fraction);
        if (attribute.kind == AttributeKind::Reference) {
            attribute.referenceUuid = field.referenceUuid;
            attribute.referenceTypeUuid = field.referenceTypeUuid;
            if (!informationRegisterReferenceTable(dbNamesText, field, &attribute.referenceTable,
                                                   error)) {
                return false;
            }
        }
        if (field.kind == InformationRegisterFieldKind::Dimension) {
            dimensions.emplace_back(0, attribute);
        } else {
            resources.emplace_back(0, attribute);
        }
    }
    if (resources.empty()) {
        setError(error, u"Регистр бухгалтерии без ресурсов платформа не принимает: "
                        u"добавьте хотя бы один ресурс");
        return false;
    }
    for (const auto& [fieldNumber, attribute] : resources) {
        (void)fieldNumber;
        if (attribute.kind != AttributeKind::Number) {
            setError(error, u"Ресурсы регистра бухгалтерии числовые: поле «" + attribute.name +
                                u"» имеет другой тип");
            return false;
        }
    }
    std::uint32_t number = table + 1;
    for (auto& field : dimensions) {
        field.first = number++;
    }
    for (auto& field : resources) {
        field.first = number++;
    }
    std::vector<std::uint32_t> byDimNumbers;
    for (std::size_t i = 0; i < dimensions.size(); ++i) {
        byDimNumbers.push_back(number++);
    }
    const std::uint32_t totalsTable = number++;
    std::vector<std::uint32_t> turnoverNumbers;
    for (std::size_t i = 0; i < resources.size(); ++i) {
        turnoverNumbers.push_back(number);
        number += 3;
    }
    const std::uint32_t corrTable = settings.correspondence ? number++ : 0;
    const std::uint32_t optionsTable = number++;

    const std::vector<AccountingIndexSpec> movementIndexes =
        accountingMovementIndexes(tableName, settings.correspondence,
                                  settings.periodAdjustmentLength, dimensions);
    v8::storage::NewTableSpec movementSpec;
    movementSpec.descriptor = accountingTableDescriptor(
        tableName, accountingMovementFields(settings, dimensions, resources), movementIndexes);
    for (const AccountingIndexSpec& index : movementIndexes) {
        movementSpec.indexes.push_back({index.keyLength, index.unique});
    }
    v8::storage::TableLocations locations;
    if (!editor.createTable(movementSpec, &locations, error)) {
        return false;
    }

    const std::u16string totalsTableName = accountingRegisterTotalsTableName(totalsTable);
    const std::vector<AccountingIndexSpec> totalsIndexes =
        accountingTotalsIndexes(totalsTableName, settings, dimensions);
    v8::storage::NewTableSpec totalsSpec;
    totalsSpec.descriptor = accountingTableDescriptor(
        totalsTableName, accountingTotalsFields(settings, dimensions, resources), totalsIndexes);
    for (const AccountingIndexSpec& index : totalsIndexes) {
        totalsSpec.indexes.push_back({index.keyLength, index.unique});
    }
    if (!editor.createTable(totalsSpec, &locations, error)) {
        return false;
    }

    if (settings.correspondence) {
        const std::u16string corrTableName = accountingRegisterCorrTableName(corrTable);
        const std::vector<AccountingIndexSpec> corrIndexes =
            accountingCorrIndexes(corrTableName, settings, dimensions);
        v8::storage::NewTableSpec corrSpec;
        corrSpec.descriptor = accountingTableDescriptor(
            corrTableName, accountingCorrFields(settings, dimensions, resources), corrIndexes);
        for (const AccountingIndexSpec& index : corrIndexes) {
            corrSpec.indexes.push_back({index.keyLength, index.unique});
        }
        if (!editor.createTable(corrSpec, &locations, error)) {
            return false;
        }
    }

    const std::u16string optionsTableName = accountingRegisterOptionsTableName(optionsTable);
    const std::vector<AccountingIndexSpec> optionsIndexes =
        accountingOptionsIndexes(optionsTableName);
    v8::storage::NewTableSpec optionsSpec;
    optionsSpec.descriptor =
        accountingTableDescriptor(optionsTableName, accountingOptionsFields(), optionsIndexes);
    for (const AccountingIndexSpec& index : optionsIndexes) {
        optionsSpec.indexes.push_back({index.keyLength, index.unique});
    }
    if (!editor.createTable(optionsSpec, &locations, error)) {
        return false;
    }

    if (!addSchemaEntryText(
            editor,
            accountingSchemaEntry(
                accountingRegisterSchemaName(table),
                table,
                accountingMovementSchemaFields(settings, recorderTable, accountTable, dimensions,
                                               resources),
                movementIndexes),
            error)) {
        return false;
    }
    if (!addSchemaEntryText(
            editor,
            accountingSchemaEntry(
                accountingRegisterTotalsSchemaName(totalsTable), totalsTable,
                accountingTotalsSchemaFields(settings, accountTable, dimensions, resources),
                totalsIndexes),
            error)) {
        return false;
    }
    if (settings.correspondence) {
        const std::vector<AccountingIndexSpec> corrIndexes =
            accountingCorrIndexes(accountingRegisterCorrTableName(corrTable), settings,
                                  dimensions);
        if (!addSchemaEntryText(
                editor,
                accountingSchemaEntry(
                    accountingRegisterCorrSchemaName(corrTable), corrTable,
                    accountingCorrSchemaFields(settings, accountTable, dimensions, resources),
                    corrIndexes),
                error)) {
            return false;
        }
    }
    if (!addSchemaEntryText(
            editor,
            accountingSchemaEntry(accountingRegisterOptionsSchemaName(optionsTable), optionsTable,
                                  accountingOptionsSchemaFields(), optionsIndexes),
            error)) {
        return false;
    }
    if (!appendAccountingRegisterToDbNames(
            editor, dbNamesText, dbNamesRecord, objectUuid, table, dimensions, resources,
            totalsTable, settings.correspondence, corrTable, optionsTable, byDimNumbers,
            turnoverNumbers, error)) {
        return false;
    }
    if (tableNumber != nullptr) {
        *tableNumber = table;
    }
    return true;
}
