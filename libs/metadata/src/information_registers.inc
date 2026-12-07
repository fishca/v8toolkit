/// Регистры сведений: поля описателя и физическая таблица `_InfoRg<номер>`
/// (ADR-0118).  Замер 8.3.27: измерения лежат в коллекции `13134203`
/// элементами `{10,…}`, ресурсы — в `13134202` элементами `{8,…}`; общий
/// узел `{27,{2,{3,{1,0,uuid},имя,синоним,комментарий,…},{"Pattern",тип}},…}`
/// тот же, что у реквизита документа.  Таблица повторяет платформенную:
/// `_PERIOD` у периодического регистра, затем измерения и ресурсы, индексы
/// `ByPeriod`/`ByDims` (у непериодического — один уникальный по измерениям).

namespace {

constexpr char16_t kInformationRegisterResourceCollection[] =
    u"13134202-f60b-11d5-a3c7-0050bae0a776";
constexpr char16_t kInformationRegisterDimensionCollection[] =
    u"13134203-f60b-11d5-a3c7-0050bae0a776";
constexpr char16_t kInformationRegisterFieldLabel[] =
    u"00000000-0000-0000-0000-000000000000";
constexpr char16_t kInformationRegisterFieldWrap[] =
    u"5c14e26f-099b-4d37-84a6-b433d87400da";

/// Имя таблицы в 1CD: `_InfoRg350`.
std::u16string informationRegisterTableName(std::uint32_t number) {
    return u"_InfoRg" + numberText(number);
}

/// Имя таблицы в `DBSCHEMA`: `InfoRg350`.
std::u16string informationRegisterSchemaName(std::uint32_t number) {
    return u"InfoRg" + numberText(number);
}

/// Буква типа поля в имени индекса и в `DBSCHEMA`.
char16_t informationRegisterTypeCode(AttributeKind kind) {
    switch (kind) {
    case AttributeKind::Reference:
        return u'R';
    case AttributeKind::Number:
        return u'N';
    case AttributeKind::Date:
        return u'T';
    case AttributeKind::Boolean:
        return u'L';
    case AttributeKind::String:
    default:
        return u'S';
    }
}

/// Ширина поля в ключе индекса (замер: дата — 7, ссылка — 16, строка —
/// 2·длина + 2, число — 1 + (разряды + 1) / 2).
std::uint32_t informationRegisterKeyWidth(const AttributeResult& attribute) {
    switch (attribute.kind) {
    case AttributeKind::Reference:
        return 16;
    case AttributeKind::Number:
        return 1 + (attribute.digits + 1) / 2;
    case AttributeKind::Date:
        return 7;
    case AttributeKind::Boolean:
        return 1;
    case AttributeKind::String:
    default:
        return attribute.length * 2 + 2;
    }
}

std::u16string informationRegisterKeySuffix(
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& fields) {
    std::u16string suffix;
    for (const auto& [number, attribute] : fields) {
        (void)number;
        suffix.push_back(informationRegisterTypeCode(attribute.kind));
    }
    return suffix;
}

/// Элемент измерения или ресурса.  Ядро повторяет измерение «Вид» регистра
/// `МобильныеОтчеты` (замер ADR-0118): пустые значения заполнения и минимума —
/// `{"U"}`, хвост измерения `0,0,0,1,1,1,0`, ресурса — `0,1,1,0,{1,…}`.
std::u16string informationRegisterFieldItem(const InformationRegisterFieldDraft& field) {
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
    std::u16string core = u"{27,\r\n{2,\r\n{3,\r\n{1,0,";
    core += field.uuid.empty() ? v8::base::Guid::generate().toString() : field.uuid;
    core += u"},";
    core += quoteString(field.name);
    core += u",\r\n";
    core += localizedList(field.synonym);
    core += u",";
    core += quoteString(field.comment);
    core += u",0,0,";
    core += kInformationRegisterFieldLabel;
    core += u",0},\r\n{\"Pattern\",\r\n";
    core += pattern;
    core += u"\r\n}\r\n},0,\r\n{0},\r\n{0},0,\"\",0,\r\n{\"U\"},\r\n{\"U\"},0,";
    core += kInformationRegisterFieldLabel;
    core += u",2,0,\r\n{5006,0},\r\n{3,0,0},\r\n{0,0},0,\r\n{0},\r\n{\"U\"},0,0,0}";
    if (field.kind == InformationRegisterFieldKind::Dimension) {
        return u"{10," + core + u",0,0,0,1,1,1,0}";
    }
    return u"{8," + core + u",0,1,1,0,{1," + std::u16string(kInformationRegisterFieldLabel) + u"}}";
}

/// Заменяет пустую заготовку коллекции (`{uuid,0}`) элементами полей.
bool replaceInformationRegisterCollection(std::u16string* text, std::u16string_view collectionUuid,
                                          const std::vector<std::u16string>& items,
                                          std::u16string* error) {
    const std::u16string marker = u"{" + std::u16string(collectionUuid) + u",0}";
    const std::size_t position = text->find(marker);
    if (position == std::u16string::npos) {
        setError(error, u"В шаблоне регистра сведений нет коллекции " +
                            std::u16string(collectionUuid));
        return false;
    }
    if (items.empty()) {
        return true;
    }
    std::u16string replacement = u"{" + std::u16string(collectionUuid) + u"," +
                                 numberText(items.size());
    for (const std::u16string& item : items) {
        replacement += u",{" + item + u",0}";
    }
    replacement += u"}";
    text->replace(position, marker.size(), replacement);
    return true;
}

/// Находит строку `DBNames` по UUID объекта: вид таблицы и номер.
bool findDbNamesEntry(std::u16string_view dbNamesText, std::u16string_view objectUuid,
                      std::u16string* tableKind, std::uint32_t* number) {
    cf::TextNode root;
    if (!cf::parseText(dbNamesText, root, nullptr) || !root.isList() || root.children.size() < 2) {
        return false;
    }
    const cf::TextNode& inner = root.children[1];
    if (!inner.isList()) {
        return false;
    }
    for (std::size_t i = 2; i < inner.children.size(); ++i) {
        const cf::TextNode& entry = inner.children[i];
        if (!entry.isList() || entry.children.size() < 3) {
            continue;
        }
        if (entry.children[0].normalizedGuid() != objectUuid) {
            continue;
        }
        *tableKind = entry.children[1].scalar();
        *number = static_cast<std::uint32_t>(entry.children[2].toInteger());
        return true;
    }
    return false;
}

/// Следующий свободный номер поля по строкам `{uuid,"Fld",N}`.
std::uint32_t nextInformationRegisterFieldNumber(std::u16string_view dbNamesText) {
    cf::TextNode root;
    if (!cf::parseText(dbNamesText, root, nullptr) || !root.isList() || root.children.size() < 2) {
        return 1;
    }
    const cf::TextNode& inner = root.children[1];
    if (!inner.isList()) {
        return 1;
    }
    std::uint32_t maximum = 0;
    for (std::size_t i = 2; i < inner.children.size(); ++i) {
        const cf::TextNode& entry = inner.children[i];
        if (!entry.isList() || entry.children.size() < 3) {
            continue;
        }
        if (entry.children[1].scalar() != u"Fld") {
            continue;
        }
        const std::uint32_t number =
            static_cast<std::uint32_t>(entry.children[2].toInteger());
        if (number > maximum) {
            maximum = number;
        }
    }
    return maximum + 1;
}

/// Табличное имя цели ссылки в `DBSCHEMA`: вид из `DBNames` плюс номер.
bool informationRegisterReferenceTable(std::u16string_view dbNamesText,
                                       const InformationRegisterFieldDraft& field,
                                       std::u16string* table, std::u16string* error) {
    if (!field.referenceTable.empty()) {
        *table = field.referenceTable;
        return true;
    }
    std::u16string kind;
    std::uint32_t number = 0;
    if (field.referenceUuid.empty() ||
        !findDbNamesEntry(dbNamesText, field.referenceUuid, &kind, &number)) {
        setError(error, u"У ссылочного поля «" + field.name +
                            u"» нет таблицы цели в DBNames");
        return false;
    }
    // `Reference`/`Document`/`Enum`/`Chrc` — так платформа называет таблицы.
    *table = kind + numberText(number);
    return true;
}

/// Тип поля регистра в `DBSCHEMA`: дата — `T` (не `D`, как у реквизита
/// справочника), остальные раскладки те же.
std::u16string informationRegisterSchemaType(const AttributeResult& attribute) {
    if (attribute.kind == AttributeKind::Date) {
        return u"{\"T\",0,0,\"\",0}";
    }
    return tabularSchemaType(attribute);
}

std::u16string buildInformationRegisterTableDescriptor(
    std::uint32_t number, bool periodic,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& dimensions,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& resources,
    std::uint32_t indexBase) {
    const std::u16string table = informationRegisterTableName(number);
    const std::u16string crlf = u"\n";
    std::u16string fields;
    const auto appendLine = [&](const std::u16string& line) {
        if (!fields.empty()) {
            fields += u"," + crlf;
        }
        fields += line;
    };
    if (periodic) {
        appendLine(u"{\"_PERIOD\",\"DT\",0,0,0,\"CS\"}");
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
    std::u16string text;
    text += u"{\"" + table + u"\",0," + crlf;
    text += u"{\"Fields\"," + crlf;
    text += fields + crlf;
    text += u"}," + crlf;
    text += u"{\"Indexes\"," + crlf;
    const std::u16string indexTable = [&]() {
        std::u16string upper = table;
        for (char16_t& ch : upper) {
            if (ch >= u'a' && ch <= u'z') {
                ch = static_cast<char16_t>(ch - u'a' + u'A');
            }
        }
        return upper;
    }();
    std::vector<std::pair<std::u16string, std::vector<std::pair<std::u16string, std::uint32_t>>>>
        indexes;
    const auto dimensionFields = [&]() {
        std::vector<std::pair<std::u16string, std::uint32_t>> result;
        for (const auto& [fieldNumber, attribute] : dimensions) {
            result.emplace_back(attributeFieldName(fieldNumber, attribute.kind),
                                informationRegisterKeyWidth(attribute));
        }
        return result;
    }();
    const std::u16string dimensionSuffix = informationRegisterKeySuffix(dimensions);
    if (periodic) {
        std::vector<std::pair<std::u16string, std::uint32_t>> byPeriod;
        byPeriod.emplace_back(u"_PERIOD", 7);
        byPeriod.insert(byPeriod.end(), dimensionFields.begin(), dimensionFields.end());
        indexes.emplace_back(indexTable + u"_BYPERIOD_" + u"T" + dimensionSuffix, byPeriod);
        std::vector<std::pair<std::u16string, std::uint32_t>> byDims = dimensionFields;
        byDims.emplace_back(u"_PERIOD", 7);
        indexes.emplace_back(indexTable + u"_BYDIMS_" + dimensionSuffix + u"T", byDims);
        // Дополнительные индексы — по одному на каждое измерение, начиная со
        // второго: (D1..D(i-1), Period, Di..DN) (замер «ЦеныТоваров»).
        for (std::size_t i = 2; i <= dimensions.size(); ++i) {
            std::vector<std::pair<std::u16string, std::uint32_t>> key;
            std::u16string suffix;
            for (std::size_t k = 0; k + 1 < i; ++k) {
                key.push_back(dimensionFields[k]);
                suffix.push_back(informationRegisterTypeCode(
                    dimensions[k].second.kind));
            }
            key.emplace_back(u"_PERIOD", 7);
            suffix.push_back(u'T');
            for (std::size_t k = i - 1; k < dimensionFields.size(); ++k) {
                key.push_back(dimensionFields[k]);
                suffix.push_back(informationRegisterTypeCode(
                    dimensions[k].second.kind));
            }
            indexes.emplace_back(indexTable + u"_BYDIMS" +
                                     numberText(indexBase + i - 2) + u"_" + suffix,
                                 key);
        }
    } else if (!dimensionFields.empty()) {
        indexes.emplace_back(indexTable + u"_BYDIMS_" + dimensionSuffix, dimensionFields);
    }
    std::u16string indexText;
    for (std::size_t i = 0; i < indexes.size(); ++i) {
        if (i != 0) {
            indexText += u"," + crlf;
        }
        const auto& [name, key] = indexes[i];
        indexText += u"{\"" + name + u"\"," + numberText(periodic ? 0 : 1) + u"," + crlf;
        for (std::size_t k = 0; k < key.size(); ++k) {
            if (k != 0) {
                indexText += u"," + crlf;
            }
            indexText += u"{\"" + key[k].first + u"\"," + numberText(key[k].second) + u"}";
        }
        indexText += crlf + u"}";
    }
    text += indexText;
    if (!indexText.empty()) {
        text += crlf;
    }
    text += u"}," + crlf;
    text += u"{\"Recordlock\",\"0\"}," + crlf;
    text += u"{\"Files\",0,0,0}" + crlf;
    text += u"}";
    return text;
}

std::u16string buildInformationRegisterSchemaEntry(
    std::uint32_t number, bool periodic,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& dimensions,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& resources,
    std::uint32_t indexBase) {
    const std::u16string crlf = u"\r\n";
    std::u16string text;
    text += u"{\"" + informationRegisterSchemaName(number) + u"\",\"N\"," + numberText(number) +
            u",\"\"," + crlf;
    const std::size_t fieldCount = (periodic ? 1 : 0) + dimensions.size() + resources.size();
    text += u"{" + numberText(fieldCount) + u"," + crlf;
    std::vector<std::u16string> fieldLines;
    if (periodic) {
        fieldLines.push_back(u"{\"Period\",0," + crlf + u"{1," + crlf + u"{\"T\",0,0,\"\",0}" +
                             crlf + u"},\"\",0}");
    }
    const auto appendField = [&](const std::u16string& name, const AttributeResult& attribute) {
        fieldLines.push_back(u"{\"" + name + u"\",0," + crlf + u"{1," + crlf +
                             informationRegisterSchemaType(attribute) + crlf +
                             u"},\"\",0}");
    };
    for (const auto& [fieldNumber, attribute] : dimensions) {
        appendField(u"Fld" + numberText(fieldNumber), attribute);
    }
    for (const auto& [fieldNumber, attribute] : resources) {
        appendField(u"Fld" + numberText(fieldNumber), attribute);
    }
    for (std::size_t i = 0; i < fieldLines.size(); ++i) {
        if (i != 0) {
            text += u"," + crlf;
        }
        text += fieldLines[i];
    }
    text += u"}," + crlf;
    text += u"{0}," + crlf;
    std::vector<std::u16string> indexLines;
    const auto indexFields = [](const std::vector<std::pair<std::u16string, std::uint32_t>>& key) {
        std::u16string fields;
        for (std::size_t i = 0; i < key.size(); ++i) {
            if (i != 0) {
                fields += u",";
            }
            fields += u"\"" + key[i].first + u"\"";
        }
        return u"{" + numberText(key.size()) + u"," + fields + u"}";
    };
    // В `DBSCHEMA` поля индекс��в называются `Fld<n>` (без подчёркивания и
    // суффикса `RREF`, который платформа добавляет в 1CD-дескрипторе).
    const auto toKey = [](const std::vector<std::pair<std::uint32_t, AttributeResult>>& list) {
        std::vector<std::pair<std::u16string, std::uint32_t>> key;
        for (const auto& [fieldNumber, attribute] : list) {
            key.emplace_back(u"Fld" + numberText(fieldNumber),
                             informationRegisterKeyWidth(attribute));
        }
        return key;
    };
    const auto dimensionKeys = toKey(dimensions);
    if (periodic) {
        std::vector<std::pair<std::u16string, std::uint32_t>> byPeriod;
        byPeriod.emplace_back(u"Period", 7);
        byPeriod.insert(byPeriod.end(), dimensionKeys.begin(), dimensionKeys.end());
        indexLines.push_back(u"{\"ByPeriod\",1," + crlf + indexFields(byPeriod) +
                             u",0,0,0," + crlf + u"{0},0,0}");
        std::vector<std::pair<std::u16string, std::uint32_t>> byDims = dimensionKeys;
        byDims.emplace_back(u"Period", 7);
        indexLines.push_back(u"{\"ByDims\",1," + crlf + indexFields(byDims) + u",1,0,0," +
                             crlf + u"{0},0,0}");
        for (std::size_t i = 2; i <= dimensions.size(); ++i) {
            std::vector<std::pair<std::u16string, std::uint32_t>> key;
            for (std::size_t k = 0; k + 1 < i; ++k) {
                key.push_back(dimensionKeys[k]);
            }
            key.emplace_back(u"Period", 7);
            for (std::size_t k = i - 1; k < dimensionKeys.size(); ++k) {
                key.push_back(dimensionKeys[k]);
            }
            indexLines.push_back(u"{\"ByDims" + numberText(indexBase + i - 2) + u"\",1," + crlf +
                                 indexFields(key) + u",0,0,0," + crlf + u"{0},0,0}");
        }
    } else if (!dimensionKeys.empty()) {
        std::vector<std::pair<std::u16string, std::uint32_t>> byDims = dimensionKeys;
        indexLines.push_back(u"{\"ByDims\",1," + crlf + indexFields(byDims) + u",1,0,0," +
                             crlf + u"{0},0,0}");
    }
    text += u"{" + numberText(indexLines.size()) + u"," + crlf;
    for (std::size_t i = 0; i < indexLines.size(); ++i) {
        if (i != 0) {
            text += u"," + crlf;
        }
        text += indexLines[i];
    }
    if (!indexLines.empty()) {
        text += crlf;
    }
    text += u"}," + crlf;
    text += u"1,\"S\"," + crlf;
    text += u"{0}," + crlf;
    text += u"{0},\"\",0,0}";
    return text;
}

/// Дописывает в `DBNames` строки полей и таблицы регистра: внешний счётчик
/// растёт на один (именно столько платформа заняла под `_InfoRg` в замере),
/// внутренний — на число полей плюс строку `InfoRg`.
bool appendInformationRegisterToDbNames(DatabaseEditor& editor, std::u16string& dbNamesText,
                                        std::uint32_t dbNamesRecord, const std::u16string& uuid,
                                        std::uint32_t table,
                                        const std::vector<std::pair<std::uint32_t, AttributeResult>>&
                                            fields,
                                        std::u16string* error) {
    ListBounds bounds;
    if (!findTwoLevelList(dbNamesText, bounds, error)) {
        return false;
    }
    const std::uint64_t outer = counterAt(dbNamesText, bounds.outerStart) + 1;
    std::vector<std::u16string> entries;
    for (const auto& [fieldNumber, attribute] : fields) {
        entries.push_back(buildDbNamesEntry(attribute.uuid, u"Fld", fieldNumber));
    }
    entries.push_back(buildDbNamesEntry(uuid, u"InfoRg", table));
    for (const std::u16string& entry : entries) {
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

} // namespace

bool replaceInformationRegisterFields(std::u16string* descriptorText,
                                      const std::vector<InformationRegisterFieldDraft>& fields,
                                      std::u16string* error) {
    if (descriptorText == nullptr) {
        setError(error, u"Не передан описатель регистра");
        return false;
    }
    std::vector<std::u16string> dimensions;
    std::vector<std::u16string> resources;
    for (const InformationRegisterFieldDraft& field : fields) {
        std::u16string item = informationRegisterFieldItem(field);
        if (item.empty()) {
            setError(error, u"Не удалось построить поле регистра «" + field.name + u"»");
            return false;
        }
        if (field.kind == InformationRegisterFieldKind::Dimension) {
            dimensions.push_back(std::move(item));
        } else {
            resources.push_back(std::move(item));
        }
    }
    if (!replaceInformationRegisterCollection(descriptorText, kInformationRegisterDimensionCollection,
                                              dimensions, error)) {
        return false;
    }
    return replaceInformationRegisterCollection(descriptorText, kInformationRegisterResourceCollection,
                                                resources, error);
}

bool parseInformationRegisterFields(std::u16string_view descriptorText,
                                    std::vector<InformationRegisterFieldInfo>* fields,
                                    std::u16string* error) {
    if (fields == nullptr) {
        setError(error, u"Не передан список полей регистра");
        return false;
    }
    fields->clear();
    cf::TextNode root;
    if (!cf::parseText(descriptorText, root, nullptr) || !root.isList()) {
        setError(error, u"Описатель регистра не разобран");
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
                    // Локализованная строка: `{1,"ru","Текст"}` или
                    // `{2,{1,"ru",…},{1,"en",…}}`.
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
                    } else if (typeKind == u"D") {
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
    parseCollection(kInformationRegisterDimensionCollection, InformationRegisterFieldKind::Dimension);
    parseCollection(kInformationRegisterResourceCollection, InformationRegisterFieldKind::Resource);
    return true;
}

bool createInformationRegisterTable(DatabaseEditor& editor, const std::u16string& objectUuid,
                                    const std::vector<InformationRegisterFieldDraft>& fields,
                                    bool periodic, std::uint32_t* tableNumber,
                                    std::u16string* error) {
    if (fields.empty()) {
        setError(error, u"Регистр без измерений и ресурсов платформа не принимает");
        return false;
    }
    if (std::none_of(fields.begin(), fields.end(), [](const InformationRegisterFieldDraft& field) {
            return field.kind == InformationRegisterFieldKind::Dimension;
        })) {
        setError(error, u"Регистр сведений без измерений платформа не принимает");
        return false;
    }
    std::u16string dbNamesText;
    std::uint32_t dbNamesRecord = 0;
    if (!readDbNames(editor, dbNamesText, dbNamesRecord, error)) {
        return false;
    }
    ListBounds bounds;
    if (!findTwoLevelList(dbNamesText, bounds, error)) {
        return false;
    }
    const std::uint64_t outer = counterAt(dbNamesText, bounds.outerStart);
    const auto table = static_cast<std::uint32_t>(outer + 1);
    const std::u16string tableName = informationRegisterTableName(table);
    if (editor.findTable(tableName) != nullptr) {
        setError(error, u"Таблица " + tableName + u" уже есть в базе");
        return false;
    }
    std::uint32_t nextField = nextInformationRegisterFieldNumber(dbNamesText);
    std::vector<std::pair<std::uint32_t, AttributeResult>> dimensions;
    std::vector<std::pair<std::uint32_t, AttributeResult>> resources;
    std::vector<std::pair<std::uint32_t, AttributeResult>> ordered;
    for (const InformationRegisterFieldDraft& field : fields) {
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
        const std::uint32_t number = nextField++;
        ordered.emplace_back(number, attribute);
        if (field.kind == InformationRegisterFieldKind::Dimension) {
            dimensions.emplace_back(number, attribute);
        } else {
            resources.emplace_back(number, attribute);
        }
    }
    v8::storage::NewTableSpec spec;
    const std::uint32_t indexBase = nextField;
    spec.descriptor = buildInformationRegisterTableDescriptor(table, periodic, dimensions, resources,
                                                              indexBase);
    const auto keyWidth = [](const std::vector<std::pair<std::uint32_t, AttributeResult>>& list,
                             bool withPeriod) {
        std::uint32_t width = withPeriod ? 7 : 0;
        for (const auto& [number, attribute] : list) {
            (void)number;
            width += informationRegisterKeyWidth(attribute);
        }
        return width;
    };
    if (periodic) {
        spec.indexes.push_back({7 + keyWidth(dimensions, false), false});
        spec.indexes.push_back({keyWidth(dimensions, false) + 7, false});
        for (std::size_t i = 2; i <= dimensions.size(); ++i) {
            std::uint32_t width = 0;
            for (std::size_t k = 0; k + 1 < i; ++k) {
                width += informationRegisterKeyWidth(dimensions[k].second);
            }
            width += 7;
            for (std::size_t k = i - 1; k < dimensions.size(); ++k) {
                width += informationRegisterKeyWidth(dimensions[k].second);
            }
            spec.indexes.push_back({width, false});
        }
    } else if (!dimensions.empty()) {
        spec.indexes.push_back({keyWidth(dimensions, false), true});
    }
    v8::storage::TableLocations locations;
    if (!editor.createTable(spec, &locations, error)) {
        return false;
    }
    if (!addSchemaEntryText(editor, buildInformationRegisterSchemaEntry(table, periodic, dimensions,
                                                                       resources, indexBase),
                            error)) {
        return false;
    }
    std::vector<std::pair<std::uint32_t, AttributeResult>> all = dimensions;
    all.insert(all.end(), resources.begin(), resources.end());
    if (!appendInformationRegisterToDbNames(editor, dbNamesText, dbNamesRecord, objectUuid, table,
                                            all, error)) {
        return false;
    }
    if (tableNumber != nullptr) {
        *tableNumber = table;
    }
    return true;
}
