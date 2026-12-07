/// Регистры накопления: поля описателя, физические таблицы движений
/// `_AccumRg<номер>` и итогов `_AccumRgT<номер>` / `_AccumRgTn<номер>`
/// (ADR-0119).
///
/// Замер 8.3.27: измерения лежат в коллекции `b64d9a43` элементами
/// `{8,{27,…},0,0,1,1}`, ресурсы — в `b64d9a41` элементами `{5,{27,…},1}`;
/// запись коллекции обёрнута в `{элемент,0}`.  Вид регистра — число в
/// описателе: 0 — остатки, 1 — обороты.  У регистра один документ-регистратор,
/// поэтому таблица движений не содержит `_RECORDERTREF`, а поле `Recorder`
/// в `DBSCHEMA` типизировано таблицей этого документа.
///
/// Платформа не принимает регистр без ресурсов (замер: «У регистра не
/// определено ни одного ресурса»); измерений может не быть.  Регистр без
/// документа-регистратора тоже не принимается («Ни один из документов не
/// является регистратором»), поэтому создание правит ещё и описатель
/// документа.

namespace {

/// Конец значения-списка `{…}` с учётом строк (определение — в
/// `object_engine.inc`, включаемом после этого файла).
std::size_t balancedValueEnd(std::u16string_view text, std::size_t start, bool* ok);

constexpr char16_t kAccumulationRegisterResourceCollection[] =
    u"b64d9a41-1642-11d6-a3c7-0050bae0a776";
constexpr char16_t kAccumulationRegisterDimensionCollection[] =
    u"b64d9a43-1642-11d6-a3c7-0050bae0a776";
constexpr char16_t kAccumulationRegisterFieldLabel[] =
    u"00000000-0000-0000-0000-000000000000";

/// UUID типа стандартного реквизита в блоке `{1,{1,<N>,…}}` описателя:
/// платформа пишет его у каждого реквизита (замер ADR-0119).
constexpr char16_t kAccumulationStandardAttributeUuid[] =
    u"510405d3-2a0c-4fea-960a-7fee59b32f9b";

/// Карта типов стандартных реквизитов.  Одинакова у всех реквизитов, кроме
/// признака «выдавать ошибку» при проверке заполнения: у «Периода» оборотного
/// регистра платформа пишет вариант с `1` (замер ADR-0119).
constexpr char16_t kAccumulationStandardAttributeMap[] = uR"V8({14,25,1183c14f-f814-49c6-9233-a3c26b3f64cf,{"#",9ad557b1-249e-48dc-824b-3e149ecf10a6,{3,0,0}},2723eb98-b4c1-498a-a6f3-70444757902f,{"#",98ea8e5a-b586-442b-b944-6e3447734aa7,0},2bbba66b-fabf-4863-8ba3-54b3c64c896e,{"B",0},2c8143d5-4248-4c43-8bfb-307c0be2e415,{"B",0},33c74a4d-561f-4bc0-9eaa-8d21c893c0a9,{"#",ad3615c5-aae6-4725-89be-91827523abd9,{ad3615c5-aae6-4725-89be-91827523abd9,0}},3b10624f-1e3d-495d-8093-25225efc5313,{"#",502b7765-f89c-4fd0-924f-0a28d3dc09b7,{502b7765-f89c-4fd0-924f-0a28d3dc09b7,0}},3eaf5a8b-06d6-47b0-ac7d-a9698247f499,{"U"},4690ff70-e3fa-4914-9127-6a9acc5fc949,{"#",87024738-fc2a-4436-ada1-df79d395c424,{0}},4de03908-56f4-4396-a61e-17253afca9ac,{"B",0},580c29e2-8af4-4258-882a-7cf8073e61c8,{"#",87024738-fc2a-4436-ada1-df79d395c424,{0}},6c4f7074-e7d4-48eb-b31b-132873666262,{"#",157fa490-4ce9-11d4-9415-008048da11f9,{1,00000000-0000-0000-0000-000000000000}},6e3a1131-37a3-4da5-8895-572d9d0c9db6,{"#",ace3fd07-11b2-477e-ab7f-36f0ea37c8dd,{ace3fd07-11b2-477e-ab7f-36f0ea37c8dd,2}},7ba608f2-e654-42a3-8885-334fe88ca910,{"#",12ca4003-ac70-450e-b897-37faf86bd313,0},88149a78-9448-4767-867b-0e650d165d2e,{"#",87024738-fc2a-4436-ada1-df79d395c424,{0}},90ae4b5d-e0fd-49ef-a008-d67c1e75038c,{"B",0},9288a8ed-b259-46d0-a8e3-70d87956ff2d,{"#",d46ea122-3201-4e5e-bed4-e669c6e463c8,{d46ea122-3201-4e5e-bed4-e669c6e463c8,1}},b02800e9-a8d1-42ab-9a12-f673e92be968,{"B",0},c65a541f-0b91-4f33-bc88-fbaaa57f9992,{"U"},cf4abea3-37b2-11d4-940f-008048da11f9,{"#",87024738-fc2a-4436-ada1-df79d395c424,{0}},cf4abea4-37b2-11d4-940f-008048da11f9,{"S",""},d4232326-022b-421e-b6d3-88e418f74327,{"#",3b8e6bdd-d648-49d5-af2f-d46d84f87dd5,{3b8e6bdd-d648-49d5-af2f-d46d84f87dd5,1}},e3da683b-c54a-457a-a243-b9b4f9bf76dd,{"#",b76a58b9-2a56-4e46-bb31-8e04ad9f31ae,{5006,0}},e6b3f5f3-bdf3-4ad0-bc60-7323b3feb208,{"U"},f49e4ced-4033-4e6c-8755-9fbaaccd6078,{"S",""},fcf503b8-1c06-454a-970c-06413e64aee5,{"#",f2eaae14-91a7-47b9-9d69-097877f41580,{0,0}}})V8";
constexpr char16_t kAccumulationStandardAttributeMapShowError[] = uR"V8({14,25,1183c14f-f814-49c6-9233-a3c26b3f64cf,{"#",9ad557b1-249e-48dc-824b-3e149ecf10a6,{3,0,0}},2723eb98-b4c1-498a-a6f3-70444757902f,{"#",98ea8e5a-b586-442b-b944-6e3447734aa7,1},2bbba66b-fabf-4863-8ba3-54b3c64c896e,{"B",0},2c8143d5-4248-4c43-8bfb-307c0be2e415,{"B",0},33c74a4d-561f-4bc0-9eaa-8d21c893c0a9,{"#",ad3615c5-aae6-4725-89be-91827523abd9,{ad3615c5-aae6-4725-89be-91827523abd9,0}},3b10624f-1e3d-495d-8093-25225efc5313,{"#",502b7765-f89c-4fd0-924f-0a28d3dc09b7,{502b7765-f89c-4fd0-924f-0a28d3dc09b7,0}},3eaf5a8b-06d6-47b0-ac7d-a9698247f499,{"U"},4690ff70-e3fa-4914-9127-6a9acc5fc949,{"#",87024738-fc2a-4436-ada1-df79d395c424,{0}},4de03908-56f4-4396-a61e-17253afca9ac,{"B",0},580c29e2-8af4-4258-882a-7cf8073e61c8,{"#",87024738-fc2a-4436-ada1-df79d395c424,{0}},6c4f7074-e7d4-48eb-b31b-132873666262,{"#",157fa490-4ce9-11d4-9415-008048da11f9,{1,00000000-0000-0000-0000-000000000000}},6e3a1131-37a3-4da5-8895-572d9d0c9db6,{"#",ace3fd07-11b2-477e-ab7f-36f0ea37c8dd,{ace3fd07-11b2-477e-ab7f-36f0ea37c8dd,2}},7ba608f2-e654-42a3-8885-334fe88ca910,{"#",12ca4003-ac70-450e-b897-37faf86bd313,0},88149a78-9448-4767-867b-0e650d165d2e,{"#",87024738-fc2a-4436-ada1-df79d395c424,{0}},90ae4b5d-e0fd-49ef-a008-d67c1e75038c,{"B",0},9288a8ed-b259-46d0-a8e3-70d87956ff2d,{"#",d46ea122-3201-4e5e-bed4-e669c6e463c8,{d46ea122-3201-4e5e-bed4-e669c6e463c8,1}},b02800e9-a8d1-42ab-9a12-f673e92be968,{"B",0},c65a541f-0b91-4f33-bc88-fbaaa57f9992,{"U"},cf4abea3-37b2-11d4-940f-008048da11f9,{"#",87024738-fc2a-4436-ada1-df79d395c424,{0}},cf4abea4-37b2-11d4-940f-008048da11f9,{"S",""},d4232326-022b-421e-b6d3-88e418f74327,{"#",3b8e6bdd-d648-49d5-af2f-d46d84f87dd5,{3b8e6bdd-d648-49d5-af2f-d46d84f87dd5,1}},e3da683b-c54a-457a-a243-b9b4f9bf76dd,{"#",b76a58b9-2a56-4e46-bb31-8e04ad9f31ae,{5006,0}},e6b3f5f3-bdf3-4ad0-bc60-7323b3feb208,{"U"},f49e4ced-4033-4e6c-8755-9fbaaccd6078,{"S",""},fcf503b8-1c06-454a-970c-06413e64aee5,{"#",f2eaae14-91a7-47b9-9d69-097877f41580,{0,0}}})V8";

/// Блок стандартных реквизитов: `{1,{1,<N>,{-9},<uuid>,<карта>,…}}`.
std::u16string accumulationStandardAttributes(bool turnovers) {
    std::vector<std::pair<const char16_t*, const char16_t*>> attributes;
    if (turnovers) {
        attributes = {{u"-5", kAccumulationStandardAttributeMap},
                      {u"-4", kAccumulationStandardAttributeMap},
                      {u"-3", kAccumulationStandardAttributeMap},
                      {u"-2", kAccumulationStandardAttributeMapShowError}};
    } else {
        attributes = {{u"-9", kAccumulationStandardAttributeMap},
                      {u"-5", kAccumulationStandardAttributeMap},
                      {u"-4", kAccumulationStandardAttributeMap},
                      {u"-3", kAccumulationStandardAttributeMap},
                      {u"-2", kAccumulationStandardAttributeMap}};
    }
    std::u16string text = u"{1,{1," + numberText(attributes.size()) + u",";
    for (std::size_t i = 0; i < attributes.size(); ++i) {
        if (i != 0) {
            text += u",";
        }
        text += u"{";
        text += attributes[i].first;
        text += u"},";
        text += kAccumulationStandardAttributeUuid;
        text += u",";
        text += attributes[i].second;
    }
    text += u"}}";
    return text;
}

/// Имя таблицы движений в 1CD: `_AccumRg350`.
std::u16string accumulationRegisterTableName(std::uint32_t number) {
    return u"_AccumRg" + numberText(number);
}

/// Имя той же таблицы в `DBSCHEMA`: `AccumRg350`.
std::u16string accumulationRegisterSchemaName(std::uint32_t number) {
    return u"AccumRg" + numberText(number);
}

/// Таблица итогов: у остатков `_AccumRgT`, у оборотов `_AccumRgTn`.
std::u16string accumulationRegisterTotalsTableName(std::uint32_t number, bool turnovers) {
    return (turnovers ? u"_AccumRgTn" : u"_AccumRgT") + numberText(number);
}

std::u16string accumulationRegisterTotalsSchemaName(std::uint32_t number, bool turnovers) {
    return (turnovers ? u"AccumRgTn" : u"AccumRgT") + numberText(number);
}

/// Ширина поля в ключе индекса: у числа — `(разряды + точность + 1) / 2`
/// (замер: `N9` — 5, `N10,2` — 6, `N16,2` — 9), у остальных типов — как у
/// ресурса регистра сведений.
std::uint32_t accumulationRegisterKeyWidth(const AttributeResult& attribute) {
    switch (attribute.kind) {
    case AttributeKind::Reference:
        return 16;
    case AttributeKind::Number:
        return (attribute.digits + attribute.fraction + 1) / 2;
    case AttributeKind::Date:
        return 7;
    case AttributeKind::Boolean:
        return 1;
    case AttributeKind::String:
    default:
        return attribute.length * 2 + 2;
    }
}

/// Элемент измерения или ресурса.  Ядро снято с ресурса `ТоварныеЗапасы`
/// (замер ADR-0119): у ресурса после `{0},{0}` стоит `1`, у измерения — `0`;
/// хвост ресурса `,1`, измерения — `,0,0,1,1`.
std::u16string accumulationRegisterFieldItem(const InformationRegisterFieldDraft& field) {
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
    core += kAccumulationRegisterFieldLabel;
    core += u",0},\r\n{\"Pattern\",\r\n";
    core += pattern;
    core += u"\r\n}\r\n},0,\r\n{0},\r\n{0},";
    core += resource ? u"1" : u"0";
    core += u",\"\",0,\r\n{\"U\"},\r\n{\"U\"},0,";
    core += kAccumulationRegisterFieldLabel;
    core += u",2,1,\r\n{5006,0},\r\n{3,0,0},\r\n{0,0},0,\r\n{0},\r\n{\"S\",\"\"},0,0,0}";
    if (resource) {
        return u"{5," + core + u",1}";
    }
    return u"{8," + core + u",0,0,1,1}";
}

/// Табличное имя документа-регистратора в `DBSCHEMA`: вид из `DBNames`
/// (`Document`) плюс номер.
bool accumulationRecorderTable(std::u16string_view dbNamesText,
                               const std::u16string& recorderUuid, std::u16string* table,
                               std::u16string* error) {
    std::u16string kind;
    std::uint32_t number = 0;
    if (recorderUuid.empty() ||
        !findDbNamesEntry(dbNamesText, recorderUuid, &kind, &number)) {
        setError(error, u"У документа-регистратора нет таблицы в DBNames");
        return false;
    }
    *table = kind + numberText(number);
    return true;
}

/// Дескриптор таблицы движений: `_PERIOD`, `_RECORDERRREF`, `_LINENO`,
/// `_ACTIVE`, у остатков ещё `_RECORDKIND`, затем измерения и ресурсы.
/// Индексы: уникальный `(Period, Recorder, LineNo)` и уникальный
/// `(Recorder, LineNo)` — так их создаёт платформа для регистра с одним
/// документом-регистратором (замер ADR-0119).
std::u16string buildAccumulationRecordTableDescriptor(
    std::uint32_t number, bool turnovers,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& dimensions,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& resources) {
    const std::u16string table = accumulationRegisterTableName(number);
    const std::u16string crlf = u"\n";
    std::u16string fields;
    const auto appendLine = [&](const std::u16string& line) {
        if (!fields.empty()) {
            fields += u"," + crlf;
        }
        fields += line;
    };
    appendLine(u"{\"_PERIOD\",\"DT\",0,0,0,\"CS\"}");
    appendLine(u"{\"_RECORDERRREF\",\"B\",0,16,0,\"CS\"}");
    appendLine(u"{\"_LINENO\",\"N\",0,9,0,\"CI\"}");
    appendLine(u"{\"_ACTIVE\",\"L\",0,0,0,\"CI\"}");
    if (!turnovers) {
        appendLine(u"{\"_RECORDKIND\",\"N\",0,1,0,\"CI\"}");
    }
    for (const auto& [fieldNumber, attribute] : dimensions) {
        for (const std::u16string& line : attributeFieldLines(fieldNumber, attribute)) {
            appendLine(line);
        }
    }
    for (const auto& [fieldNumber, attribute] : resources) {
        for (const std::u16string& line : attributeFieldLines(fieldNumber, attribute)) {
            appendLine(line);
        }
    }
    std::u16string upper = table;
    for (char16_t& ch : upper) {
        if (ch >= u'a' && ch <= u'z') {
            ch = static_cast<char16_t>(ch - u'a' + u'A');
        }
    }
    const std::u16string indexKeys[][2] = {
        {upper + u"_1", u"{\"_PERIOD\",7},\n{\"_RECORDERRREF\",16},\n{\"_LINENO\",5}"},
        {upper + u"_2", u"{\"_RECORDERRREF\",16},\n{\"_LINENO\",5}"},
    };
    std::u16string text;
    text += u"{\"" + table + u"\",0," + crlf;
    text += u"{\"Fields\"," + crlf;
    text += fields + crlf;
    text += u"}," + crlf;
    text += u"{\"Indexes\"," + crlf;
    for (std::size_t i = 0; i < 2; ++i) {
        if (i != 0) {
            text += u"," + crlf;
        }
        text += u"{\"" + indexKeys[i][0] + u"\",1," + crlf;
        text += indexKeys[i][1] + crlf;
        text += u"}";
    }
    text += crlf + u"}," + crlf;
    text += u"{\"Recordlock\",\"0\"}," + crlf;
    text += u"{\"Files\",0,0,0}" + crlf;
    text += u"}";
    return text;
}

/// Поле итогов: число расширяется до `N16,<точность>` (замер: ресурс `N10,2`
/// в таблице итогов стал `N16,2`), остальные типы переносятся как есть.
std::u16string accumulationTotalsFieldLine(std::uint32_t fieldNumber,
                                           const AttributeResult& attribute) {
    if (attribute.kind == AttributeKind::Number) {
        return u"{\"" + attributeFieldName(fieldNumber, AttributeKind::Number) + u"\",\"N\",0,16," +
               numberText(attribute.fraction) + u",\"CI\"}";
    }
    return attributeFieldLines(fieldNumber, attribute).front();
}

/// Дескриптор таблицы итогов: `_PERIOD`, измерения, ресурсы и `_SPLITTER`;
/// индекс — уникальный `(Period, измерения, Splitter)`.
std::u16string buildAccumulationTotalsTableDescriptor(
    std::uint32_t number, bool turnovers,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& dimensions,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& resources) {
    const std::u16string table = accumulationRegisterTotalsTableName(number, turnovers);
    const std::u16string crlf = u"\n";
    std::u16string fields;
    const auto appendLine = [&](const std::u16string& line) {
        if (!fields.empty()) {
            fields += u"," + crlf;
        }
        fields += line;
    };
    appendLine(u"{\"_PERIOD\",\"DT\",0,0,0,\"CS\"}");
    for (const auto& [fieldNumber, attribute] : dimensions) {
        appendLine(attributeFieldLines(fieldNumber, attribute).front());
    }
    for (const auto& [fieldNumber, attribute] : resources) {
        appendLine(accumulationTotalsFieldLine(fieldNumber, attribute));
    }
    appendLine(u"{\"_SPLITTER\",\"N\",0,10,0,\"CI\"}");
    std::u16string upper = table;
    for (char16_t& ch : upper) {
        if (ch >= u'a' && ch <= u'z') {
            ch = static_cast<char16_t>(ch - u'a' + u'A');
        }
    }
    std::u16string key = u"{\"_PERIOD\",7}";
    for (const auto& [fieldNumber, attribute] : dimensions) {
        key += u",\n{\"" + attributeFieldName(fieldNumber, attribute.kind) + u"\"," +
               numberText(accumulationRegisterKeyWidth(attribute)) + u"}";
    }
    key += u",\n{\"_SPLITTER\",6}";
    std::u16string text;
    text += u"{\"" + table + u"\",0," + crlf;
    text += u"{\"Fields\"," + crlf;
    text += fields + crlf;
    text += u"}," + crlf;
    text += u"{\"Indexes\"," + crlf;
    text += u"{\"" + upper + u"_1\",1," + crlf;
    text += key + crlf;
    text += u"}" + crlf;
    text += u"}," + crlf;
    text += u"{\"Recordlock\",\"0\"}," + crlf;
    text += u"{\"Files\",0,0,0}" + crlf;
    text += u"}";
    return text;
}

/// Запись `DBSCHEMA` таблицы движений: логические имена полей (`Period`,
/// `Recorder`, `LineNo`, `Active`, `RecordKind`, `Fld<n>`), индексы
/// `ByPeriod` и `ByRecorder`.
std::u16string buildAccumulationRecordSchemaEntry(
    std::uint32_t number, bool turnovers, const std::u16string& recorderTable,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& dimensions,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& resources) {
    const std::u16string crlf = u"\r\n";
    std::vector<std::pair<std::u16string, std::u16string>> fields;
    fields.emplace_back(u"Period", u"{\"T\",0,0,\"\",0}");
    fields.emplace_back(u"Recorder", u"{\"R\",0,0,\"" + recorderTable + u"\",3}");
    fields.emplace_back(u"LineNo", u"{\"N\",9,0,\"\",0}");
    fields.emplace_back(u"Active", u"{\"L\",0,0,\"\",0}");
    if (!turnovers) {
        fields.emplace_back(u"RecordKind", u"{\"N\",1,0,\"\",0}");
    }
    for (const auto& [fieldNumber, attribute] : dimensions) {
        fields.emplace_back(u"Fld" + numberText(fieldNumber),
                            informationRegisterSchemaType(attribute));
    }
    for (const auto& [fieldNumber, attribute] : resources) {
        fields.emplace_back(u"Fld" + numberText(fieldNumber),
                            informationRegisterSchemaType(attribute));
    }
    std::u16string text = u"{\"" + accumulationRegisterSchemaName(number) + u"\",\"N\"," +
                          numberText(number) + u",\"\"," + crlf;
    text += u"{" + numberText(fields.size()) + u"," + crlf;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (i != 0) {
            text += u"," + crlf;
        }
        text += u"{\"" + fields[i].first + u"\",0," + crlf + u"{1," + crlf + fields[i].second +
                crlf + u"},\"\",0}";
    }
    text += u"}," + crlf;
    text += u"{0}," + crlf;
    text += u"{2," + crlf;
    text += u"{\"ByPeriod\",1," + crlf + u"{3," + crlf + u"\"Period\"," + crlf + u"\"Recorder\"," +
            crlf + u"\"LineNo\"" + crlf + u"},1,0,0," + crlf + u"{0},0,0}," + crlf;
    text += u"{\"ByRecorder\",1," + crlf + u"{2," + crlf + u"\"Recorder\"," + crlf + u"\"LineNo\"" +
            crlf + u"},0,1,0," + crlf + u"{0},0,0}" + crlf;
    text += u"}," + crlf;
    text += u"1,\"S\"," + crlf;
    text += u"{0}," + crlf;
    text += u"{0},\"\",0,0}";
    return text;
}

/// Запись `DBSCHEMA` таблицы итогов: поля `Period`, `Fld<n>`, `Splitter`,
/// индекс `ByDims` по периоду, измерениям и разделителю.
std::u16string buildAccumulationTotalsSchemaEntry(
    std::uint32_t number, bool turnovers,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& dimensions,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& resources) {
    const std::u16string crlf = u"\r\n";
    std::vector<std::pair<std::u16string, std::u16string>> fields;
    fields.emplace_back(u"Period", u"{\"T\",0,0,\"\",0}");
    for (const auto& [fieldNumber, attribute] : dimensions) {
        fields.emplace_back(u"Fld" + numberText(fieldNumber),
                            informationRegisterSchemaType(attribute));
    }
    for (const auto& [fieldNumber, attribute] : resources) {
        if (attribute.kind == AttributeKind::Number) {
            fields.emplace_back(u"Fld" + numberText(fieldNumber),
                                u"{\"N\",16," + numberText(attribute.fraction) + u",\"\",0}");
        } else {
            fields.emplace_back(u"Fld" + numberText(fieldNumber),
                                informationRegisterSchemaType(attribute));
        }
    }
    fields.emplace_back(u"Splitter", u"{\"N\",10,0,\"\",0}");
    std::u16string key = u"{";
    key += numberText(dimensions.size() + 2) + u",\r\n\"Period\"";
    for (const auto& [fieldNumber, attribute] : dimensions) {
        (void)attribute;
        key += u",\r\n\"Fld" + numberText(fieldNumber) + u"\"";
    }
    key += u",\r\n\"Splitter\"";
    std::u16string text = u"{\"" + accumulationRegisterTotalsSchemaName(number, turnovers) +
                          u"\",\"N\"," + numberText(number) + u",\"\"," + crlf;
    text += u"{" + numberText(fields.size()) + u"," + crlf;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (i != 0) {
            text += u"," + crlf;
        }
        text += u"{\"" + fields[i].first + u"\",0," + crlf + u"{1," + crlf + fields[i].second +
                crlf + u"},\"\",0}";
    }
    text += u"}," + crlf;
    text += u"{0}," + crlf;
    text += u"{1," + crlf;
    text += u"{\"ByDims\",1," + crlf + key + crlf + u"},1,0,0," + crlf + u"{0},0,0}" + crlf;
    text += u"}," + crlf;
    text += u"1,\"S\"," + crlf;
    text += u"{0}," + crlf;
    text += u"{0},\"\",0,0}";
    return text;
}

/// Дописывает в `DBNames` строки полей, таблицы движений и таблицы итогов.
/// Номер таблицы движений — следующий после внешнего счётчика; номера полей
/// и таблицы итогов идут подряд за ним, как у платформы (замер: `AccumRg322`,
/// `Fld` 323…325, `AccumRgT` 326).
bool appendAccumulationRegisterToDbNames(
    DatabaseEditor& editor, std::u16string& dbNamesText, std::uint32_t dbNamesRecord,
    const std::u16string& uuid, std::uint32_t table, std::uint32_t totalsTable,
    bool turnovers, const std::vector<std::pair<std::uint32_t, AttributeResult>>& fields,
    std::u16string* error) {
    ListBounds bounds;
    if (!findTwoLevelList(dbNamesText, bounds, error)) {
        return false;
    }
    const std::uint64_t outer = counterAt(dbNamesText, bounds.outerStart) + 1;
    std::vector<std::u16string> rendered;
    rendered.push_back(buildDbNamesEntry(uuid, u"AccumRg", table));
    for (const auto& [fieldNumber, attribute] : fields) {
        rendered.push_back(buildDbNamesEntry(attribute.uuid, u"Fld", fieldNumber));
    }
    rendered.push_back(buildDbNamesEntry(uuid, turnovers ? u"AccumRgTn" : u"AccumRgT",
                                         totalsTable));
    for (const std::u16string& entry : rendered) {
        ListBounds current;
        if (!findTwoLevelList(dbNamesText, current, error)) {
            return false;
        }
        const std::uint64_t inner = counterAt(dbNamesText, current.innerStart) + 1;
        dbNamesText = appendListItem(dbNamesText, current, outer, inner, entry);
    }
    const std::vector<std::uint8_t> bytes = encodePayload(dbNamesText);
    return editor.setBlob(kParamsTable, dbNamesRecord, u"BINARYDATA",
                          v8::storage::deflateStored(bytes), error);
}

/// Начинается ли текст описателем документа: `{1,\n{40,…}`.
bool isDocumentDescriptorText(std::u16string_view text) {
    std::size_t i = text.find(u'{');
    if (i == std::u16string_view::npos) {
        return false;
    }
    const auto skipSpace = [&]() {
        while (i < text.size() && (text[i] == u' ' || text[i] == u'\t' || text[i] == u'\r' ||
                                   text[i] == u'\n')) {
            ++i;
        }
    };
    ++i;
    skipSpace();
    if (i >= text.size() || text[i] != u'1') {
        return false;
    }
    ++i;
    skipSpace();
    if (i >= text.size() || text[i] != u',') {
        return false;
    }
    ++i;
    skipSpace();
    return text.size() - i >= 4 && text.substr(i, 4) == u"{40,";
}

/// Находит в описателе документа список `RegisterRecords`: заголовок
/// документа — `{40,…}`, список — его 25-й элемент (индекс 24).  Возвращает
/// границы и число элементов.
bool findDocumentRegisterRecords(std::u16string_view text, std::size_t* start,
                                 std::size_t* end, std::uint32_t* count,
                                 std::u16string* error) {
    std::size_t position = 0;
    while (position < text.size() && text[position] != u'{') {
        ++position;
    }
    if (position >= text.size()) {
        setError(error, u"Описатель документа не разобран");
        return false;
    }
    // Внутри корня `{1,<заголовок>,…}` заголовок — второй элемент.
    std::size_t i = position + 1;
    auto skipSpace = [&]() {
        while (i < text.size() && (text[i] == u' ' || text[i] == u'\t' || text[i] == u'\r' ||
                                   text[i] == u'\n')) {
            ++i;
        }
    };
    skipSpace();
    if (i >= text.size() || text[i] != u'1') {
        setError(error, u"Описатель документа начинается не с версии 1");
        return false;
    }
    ++i;
    skipSpace();
    if (i >= text.size() || text[i] != u',') {
        setError(error, u"Описатель документа не разобран");
        return false;
    }
    ++i;
    skipSpace();
    if (i >= text.size() || text[i] != u'{') {
        setError(error, u"У документа нет заголовка описателя");
        return false;
    }
    const std::size_t headerStart = i;
    std::size_t headerEnd = 0;
    {
        bool ok = false;
        headerEnd = balancedValueEnd(text, headerStart, &ok);
        if (!ok) {
            setError(error, u"Заголовок описателя документа не закрыт");
            return false;
        }
    }
    // Обходим элементы заголовка.
    i = headerStart + 1;
    std::size_t index = 0;
    std::size_t elementStart = 0;
    std::size_t elementEnd = 0;
    while (i < headerEnd - 1) {
        skipSpace();
        if (i >= headerEnd - 1) {
            break;
        }
        elementStart = i;
        if (text[i] == u'{') {
            bool ok = false;
            elementEnd = balancedValueEnd(text, i, &ok);
            if (!ok) {
                setError(error, u"Элемент заголовка документа не закрыт");
                return false;
            }
            i = elementEnd;
        } else {
            while (i < headerEnd - 1 && text[i] != u',') {
                ++i;
            }
            elementEnd = i;
        }
        if (index == 24) {
            break;
        }
        ++index;
        skipSpace();
        if (i < headerEnd - 1 && text[i] == u',') {
            ++i;
        }
    }
    if (index != 24) {
        setError(error, u"В заголовке документа нет списка регистрации движений");
        return false;
    }
    *start = elementStart;
    *end = elementEnd;
    std::size_t p = elementStart;
    if (text[p] != u'{') {
        setError(error, u"Список регистрации движений документа не разобран");
        return false;
    }
    ++p;
    while (p < elementEnd && (text[p] == u' ' || text[p] == u'\t' || text[p] == u'\r' ||
                              text[p] == u'\n')) {
        ++p;
    }
    if (p >= elementEnd || text[p] != u'0') {
        setError(error, u"Список регистрации движений документа не разобран");
        return false;
    }
    ++p;
    while (p < elementEnd && (text[p] == u' ' || text[p] == u'\t' || text[p] == u'\r' ||
                              text[p] == u'\n')) {
        ++p;
    }
    if (p >= elementEnd || text[p] != u',') {
        setError(error, u"Список регистрации движений документа не разобран");
        return false;
    }
    ++p;
    std::uint32_t value = 0;
    std::size_t digits = 0;
    while (p < elementEnd && text[p] >= u'0' && text[p] <= u'9') {
        value = value * 10 + static_cast<std::uint32_t>(text[p] - u'0');
        ++p;
        ++digits;
    }
    if (digits == 0) {
        setError(error, u"Список регистрации движений документа не разобран");
        return false;
    }
    *count = value;
    return true;
}

} // namespace

bool replaceAccumulationRegisterFields(
    std::u16string* descriptorText,
    const std::vector<AccumulationRegisterFieldDraft>& fields, std::u16string* error) {
    if (descriptorText == nullptr) {
        setError(error, u"Не передан описатель регистра накопления");
        return false;
    }
    std::vector<std::u16string> dimensions;
    std::vector<std::u16string> resources;
    for (const AccumulationRegisterFieldDraft& field : fields) {
        std::u16string item = accumulationRegisterFieldItem(field);
        if (item.empty()) {
            setError(error, u"Не удалось построить поле регистра накопления «" + field.name +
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
                                              kAccumulationRegisterDimensionCollection,
                                              dimensions, error)) {
        return false;
    }
    return replaceInformationRegisterCollection(descriptorText,
                                                kAccumulationRegisterResourceCollection,
                                                resources, error);
}

bool parseAccumulationRegisterFields(std::u16string_view descriptorText,
                                     std::vector<AccumulationRegisterFieldInfo>* fields,
                                     std::u16string* error) {
    if (fields == nullptr) {
        setError(error, u"Не передан список полей регистра накопления");
        return false;
    }
    fields->clear();
    cf::TextNode root;
    if (!cf::parseText(descriptorText, root, nullptr) || !root.isList()) {
        setError(error, u"Описатель регистра накопления не разобран");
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
    parseCollection(kAccumulationRegisterDimensionCollection,
                    InformationRegisterFieldKind::Dimension);
    parseCollection(kAccumulationRegisterResourceCollection,
                    InformationRegisterFieldKind::Resource);
    return true;
}

bool createAccumulationRegisterTables(
    DatabaseEditor& editor, const std::u16string& objectUuid,
    const std::vector<AccumulationRegisterFieldDraft>& fields,
    AccumulationRegisterKind kind, const std::u16string& recorderUuid,
    std::uint32_t* tableNumber, std::u16string* error) {
    const bool turnovers = kind == AccumulationRegisterKind::Turnovers;
    if (std::none_of(fields.begin(), fields.end(),
                     [](const AccumulationRegisterFieldDraft& field) {
                         return field.kind == InformationRegisterFieldKind::Resource;
                     })) {
        setError(error, u"Регистр накопления без ресурсов платформа не принимает: "
                        u"добавьте хотя бы один ресурс");
        return false;
    }
    if (recorderUuid.empty()) {
        setError(error, u"Регистр накопления без документа-регистратора платформа не "
                        u"принимает: укажите документ");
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
    ListBounds bounds;
    if (!findTwoLevelList(dbNamesText, bounds, error)) {
        return false;
    }
    const std::uint64_t outer = counterAt(dbNamesText, bounds.outerStart);
    const auto table = static_cast<std::uint32_t>(outer + 1);
    const std::u16string tableName = accumulationRegisterTableName(table);
    if (editor.findTable(tableName) != nullptr) {
        setError(error, u"Таблица " + tableName + u" уже есть в базе");
        return false;
    }
    std::vector<std::pair<std::uint32_t, AttributeResult>> dimensions;
    std::vector<std::pair<std::uint32_t, AttributeResult>> resources;
    for (const AccumulationRegisterFieldDraft& field : fields) {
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
    // Номера полей идут подряд за таблицей движений: измерения, затем ресурсы;
    // итоги — после полей (замер: `AccumRg322`, `Fld` 323…325, `AccumRgT` 326).
    std::uint32_t number = table + 1;
    for (auto& [fieldNumber, attribute] : dimensions) {
        (void)attribute;
        fieldNumber = number++;
    }
    for (auto& [fieldNumber, attribute] : resources) {
        (void)attribute;
        fieldNumber = number++;
    }
    const std::uint32_t totalsTable = number;
    v8::storage::NewTableSpec recordSpec;
    recordSpec.descriptor =
        buildAccumulationRecordTableDescriptor(table, turnovers, dimensions, resources);
    recordSpec.indexes.push_back({7 + 16 + 5, true});
    recordSpec.indexes.push_back({16 + 5, true});
    v8::storage::TableLocations locations;
    if (!editor.createTable(recordSpec, &locations, error)) {
        return false;
    }
    v8::storage::NewTableSpec totalsSpec;
    totalsSpec.descriptor =
        buildAccumulationTotalsTableDescriptor(totalsTable, turnovers, dimensions, resources);
    std::uint32_t totalsKeyWidth = 7 + 6;
    for (const auto& [fieldNumber, attribute] : dimensions) {
        (void)fieldNumber;
        totalsKeyWidth += accumulationRegisterKeyWidth(attribute);
    }
    totalsSpec.indexes.push_back({totalsKeyWidth, true});
    if (!editor.createTable(totalsSpec, &locations, error)) {
        return false;
    }
    if (!addSchemaEntryText(editor,
                            buildAccumulationRecordSchemaEntry(table, turnovers, recorderTable,
                                                               dimensions, resources),
                            error)) {
        return false;
    }
    if (!addSchemaEntryText(editor,
                            buildAccumulationTotalsSchemaEntry(totalsTable, turnovers, dimensions,
                                                               resources),
                            error)) {
        return false;
    }
    std::vector<std::pair<std::uint32_t, AttributeResult>> all = dimensions;
    all.insert(all.end(), resources.begin(), resources.end());
    if (!appendAccumulationRegisterToDbNames(editor, dbNamesText, dbNamesRecord, objectUuid,
                                             table, totalsTable, turnovers, all, error)) {
        return false;
    }
    if (tableNumber != nullptr) {
        *tableNumber = table;
    }
    return true;
}

bool appendAccumulationRegisterRecorder(std::u16string_view documentText,
                                        const std::u16string& registerUuid,
                                        std::u16string* updatedText, std::u16string* error) {
    if (updatedText == nullptr) {
        setError(error, u"Не передан описатель документа");
        return false;
    }
    std::size_t start = 0;
    std::size_t end = 0;
    std::uint32_t count = 0;
    if (!findDocumentRegisterRecords(documentText, &start, &end, &count, error)) {
        return false;
    }
    // Список — `{0,<N>,<элемент>,…}`; берём элементы после счётчика.
    std::size_t i = start + 1;
    const auto skipSpace = [&]() {
        while (i < end && (documentText[i] == u' ' || documentText[i] == u'\t' ||
                           documentText[i] == u'\r' || documentText[i] == u'\n')) {
            ++i;
        }
    };
    skipSpace();
    if (i >= end || documentText[i] != u'0') {
        setError(error, u"Список регистрации движений документа не разобран");
        return false;
    }
    ++i;
    skipSpace();
    if (i >= end || documentText[i] != u',') {
        setError(error, u"Список регистрации движений документа не разобран");
        return false;
    }
    ++i;
    skipSpace();
    while (i < end && documentText[i] >= u'0' && documentText[i] <= u'9') {
        ++i;
    }
    skipSpace();
    std::size_t innerStart = i;
    if (i < end && documentText[i] == u',') {
        ++i;
        innerStart = i;
    }
    std::size_t innerEnd = end;
    while (innerEnd > innerStart && (documentText[innerEnd - 1] == u' ' ||
                                     documentText[innerEnd - 1] == u'\t' ||
                                     documentText[innerEnd - 1] == u'\r' ||
                                     documentText[innerEnd - 1] == u'\n')) {
        --innerEnd;
    }
    const std::size_t closing = innerEnd - 1;
    if (documentText[closing] != u'}') {
        setError(error, u"Список регистрации движений документа не разобран");
        return false;
    }
    std::u16string inner(documentText.substr(innerStart, closing - innerStart));
    std::u16string item = u"\r\n{\"#\",157fa490-4ce9-11d4-9415-008048da11f9,\r\n{1,";
    item += registerUuid;
    item += u"}\r\n}";
    std::u16string rebuilt = u"{0,";
    rebuilt += numberText(count + 1);
    rebuilt += u",";
    rebuilt += inner;
    if (!inner.empty()) {
        rebuilt += u",";
    }
    rebuilt += item;
    rebuilt += u"}";
    *updatedText = std::u16string(documentText.substr(0, start));
    *updatedText += rebuilt;
    *updatedText += documentText.substr(end);
    return true;
}

bool removeAccumulationRegisterRecorder(std::u16string_view documentText,
                                        const std::u16string& registerUuid,
                                        std::u16string* updatedText, bool* changed,
                                        std::u16string* error) {
    if (updatedText == nullptr || changed == nullptr) {
        setError(error, u"Не передан описатель документа");
        return false;
    }
    *changed = false;
    std::size_t start = 0;
    std::size_t end = 0;
    std::uint32_t count = 0;
    if (!findDocumentRegisterRecords(documentText, &start, &end, &count, error)) {
        return false;
    }
    std::size_t i = start + 1;
    const auto skipSpace = [&]() {
        while (i < end && (documentText[i] == u' ' || documentText[i] == u'\t' ||
                           documentText[i] == u'\r' || documentText[i] == u'\n')) {
            ++i;
        }
    };
    skipSpace();
    if (i >= end || documentText[i] != u'0') {
        setError(error, u"Список регистрации движений документа не разобран");
        return false;
    }
    ++i;
    skipSpace();
    if (i >= end || documentText[i] != u',') {
        setError(error, u"Список регистрации движений документа не разобран");
        return false;
    }
    ++i;
    skipSpace();
    while (i < end && documentText[i] >= u'0' && documentText[i] <= u'9') {
        ++i;
    }
    skipSpace();
    std::size_t innerStart = i;
    if (i < end && documentText[i] == u',') {
        ++i;
        innerStart = i;
    }
    std::size_t closing = end;
    while (closing > innerStart && (documentText[closing - 1] == u' ' ||
                                    documentText[closing - 1] == u'\t' ||
                                    documentText[closing - 1] == u'\r' ||
                                    documentText[closing - 1] == u'\n')) {
        --closing;
    }
    --closing; // `}`
    const std::u16string reference = u"{1," + registerUuid;
    std::vector<std::u16string> kept;
    i = innerStart;
    while (i < closing) {
        skipSpace();
        if (i >= closing) {
            break;
        }
        if (documentText[i] != u'{') {
            setError(error, u"Элемент списка регистрации движений документа не разобран");
            return false;
        }
        bool ok = false;
        const std::size_t itemEnd = balancedValueEnd(documentText, i, &ok);
        if (!ok || itemEnd > end) {
            setError(error, u"Элемент списка регистрации движений документа не закрыт");
            return false;
        }
        const std::u16string item(documentText.substr(i, itemEnd - i));
        if (item.find(reference) == std::u16string::npos) {
            kept.push_back(item);
        } else {
            *changed = true;
        }
        i = itemEnd;
        skipSpace();
        if (i < closing && documentText[i] == u',') {
            ++i;
        }
    }
    if (!*changed) {
        *updatedText = std::u16string(documentText);
        return true;
    }
    std::u16string rebuilt = u"{0,";
    rebuilt += numberText(static_cast<std::uint32_t>(kept.size()));
    rebuilt += u",";
    for (std::size_t index = 0; index < kept.size(); ++index) {
        if (index != 0) {
            rebuilt += u",\r\n";
        }
        rebuilt += kept[index];
    }
    rebuilt += u"}";
    *updatedText = std::u16string(documentText.substr(0, start));
    *updatedText += rebuilt;
    *updatedText += documentText.substr(end);
    return true;
}

bool accumulationRegisterKindFromText(std::u16string_view descriptorText,
                                      AccumulationRegisterKind* kind) {
    if (kind == nullptr) {
        return false;
    }
    cf::TextNode root;
    if (!cf::parseText(descriptorText, root, nullptr) || !root.isList() ||
        root.children.size() < 2 || !root.children[1].isList()) {
        return false;
    }
    // Заголовок `{28,…}`: 0 — версия, 1..12 — TypeId/ValueId, 13 — общий блок,
    // 14 — основная форма списка, 15 — вид регистра.
    const cf::TextNode& header = root.children[1];
    if (header.children.size() <= 15) {
        return false;
    }
    *kind = header.children[15].scalar() == u"1" ? AccumulationRegisterKind::Turnovers
                                                 : AccumulationRegisterKind::Balance;
    return true;
}
