#include "v8/metadata/db_schema.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace v8::metadata {

namespace {

void setError(std::u16string* error, std::u16string text) {
    if (error != nullptr) {
        *error = std::move(text);
    }
}

std::u16string number(std::uint64_t value) {
    const std::wstring text = std::to_wstring(value);
    return std::u16string(text.begin(), text.end());
}

/// Пропускает одно значение формата 1С: строку с удвоением кавычек, список
/// любой вложенности или голый токен.
bool skipValue(std::u16string_view text, std::size_t& i) {
    while (i < text.size() && (text[i] == u' ' || text[i] == u'\r' || text[i] == u'\n' ||
                               text[i] == u'\t')) {
        ++i;
    }
    if (i >= text.size()) {
        return false;
    }
    if (text[i] == u'"') {
        ++i;
        while (i < text.size()) {
            if (text[i] == u'"') {
                if (i + 1 < text.size() && text[i + 1] == u'"') {
                    i += 2;
                    continue;
                }
                ++i;
                return true;
            }
            ++i;
        }
        return false;
    }
    if (text[i] == u'{') {
        int depth = 0;
        while (i < text.size()) {
            const char16_t ch = text[i];
            if (ch == u'"') {
                if (!skipValue(text, i)) {
                    return false;
                }
                continue;
            }
            if (ch == u'{') {
                ++depth;
                ++i;
                continue;
            }
            if (ch == u'}') {
                --depth;
                ++i;
                if (depth == 0) {
                    return true;
                }
                continue;
            }
            ++i;
        }
        return false;
    }
    while (i < text.size() && text[i] != u',' && text[i] != u'}') {
        ++i;
    }
    return true;
}

/// Находит список детей списка, начинающегося в `open`, и возвращает его
/// закрывающую скобку.
std::size_t matchingBrace(std::u16string_view text, std::size_t open) {
    std::size_t i = open;
    if (!skipValue(text, i)) {
        return std::u16string_view::npos;
    }
    return i;  // позиция за закрывающей скобкой
}

} // namespace

std::optional<std::uint32_t> schemaFieldCount(std::u16string_view schema,
                                              std::uint32_t tableNumber) {
    const std::u16string header = u"{\"Reference" + number(tableNumber) + u"\",";
    const std::size_t start = schema.find(header);
    if (start == std::u16string_view::npos) {
        return std::nullopt;
    }
    std::size_t i = start + 1;
    for (int skip = 0; skip < 4; ++skip) {  // имя, "N", номер, ""
        if (!skipValue(schema, i)) {
            return std::nullopt;
        }
        while (i < schema.size() &&
               (schema[i] == u',' || schema[i] == u'\r' || schema[i] == u'\n' || schema[i] == u' ')) {
            ++i;
        }
    }
    // Список полей: {N, {поле}, {поле}, ...}
    if (i >= schema.size() || schema[i] != u'{') {
        return std::nullopt;
    }
    ++i;
    const std::size_t countStart = i;
    while (i < schema.size() && schema[i] >= u'0' && schema[i] <= u'9') {
        ++i;
    }
    if (i == countStart) {
        return std::nullopt;
    }
    std::uint32_t count = 0;
    for (std::size_t k = countStart; k < i; ++k) {
        count = count * 10 + static_cast<std::uint32_t>(schema[k] - u'0');
    }
    return count;
}

std::optional<std::u16string> addSchemaFieldByName(std::u16string_view schema,
                                                   std::u16string_view tableName,
                                                   const TableFieldDraft& field,
                                                   std::u16string* error) {
    if (schema.empty()) {
        setError(error, u"Текст DBSCHEMA пуст");
        return std::nullopt;
    }
    if (field.name.empty()) {
        setError(error, u"У поля нет имени");
        return std::nullopt;
    }
    const std::u16string header = u"{\"" + std::u16string(tableName) + u"\",";
    const std::size_t start = schema.find(header);
    if (start == std::u16string_view::npos) {
        setError(error, u"В DBSCHEMA нет таблицы " + std::u16string(tableName));
        return std::nullopt;
    }
    std::size_t i = start + 1;
    for (int skip = 0; skip < 4; ++skip) {
        if (!skipValue(schema, i)) {
            setError(error, u"Не удалось разобрать заголовок таблицы Reference" +
                                std::u16string(tableName));
            return std::nullopt;
        }
        while (i < schema.size() && (schema[i] == u',' || schema[i] == u'\r' ||
                                     schema[i] == u'\n' || schema[i] == u' ')) {
            ++i;
        }
    }
    if (i >= schema.size() || schema[i] != u'{') {
        setError(error, u"Не удалось найти список полей Reference" + std::u16string(tableName));
        return std::nullopt;
    }
    const std::size_t listOpen = i;
    ++i;
    const std::size_t countStart = i;
    while (i < schema.size() && schema[i] >= u'0' && schema[i] <= u'9') {
        ++i;
    }
    if (i == countStart) {
        setError(error, u"Не удалось прочитать число полей Reference" + std::u16string(tableName));
        return std::nullopt;
    }
    std::uint32_t count = 0;
    for (std::size_t k = countStart; k < i; ++k) {
        count = count * 10 + static_cast<std::uint32_t>(schema[k] - u'0');
    }
    const std::size_t listEnd = matchingBrace(schema, listOpen);
    if (listEnd == std::u16string_view::npos) {
        setError(error, u"Список полей Reference" + std::u16string(tableName) + u" не закрыт");
        return std::nullopt;
    }

    // Значение типа: строка — «S» с длиной в старшем бите, число — «N» с
    // точностью, дата — «D», булево — «B».
    std::u16string typeText;
    switch (field.type) {
    case u'N':
        typeText = u"{\"N\"," + number(field.digits) + u"," + number(field.fraction) + u",\"\",0}";
        break;
    case u'D':
        typeText = u"{\"D\",0,0,\"\",0}";
        break;
    case u'B':
        typeText = u"{\"B\",0,0,\"\",0}";
        break;
    case u'R':
        if (field.compositeReference) {
            typeText = u"{2,\r\n{\"E\",0,0,\"\",0},\r\n{\"R\",0,0,\"\",4}\r\n}";
        } else {
            typeText = u"{\"R\",0,0,\"" + field.referenceTable + u"\",3}";
        }
        break;
    case u'S':
    default:
        typeText = u"{\"S\"," + number(0x80000000ull + field.length) + u",0,\"\",0}";
        break;
    }

    std::u16string result(schema);
    // Платформа разделяет поля запятой и переводом строки, а последнее поле
    // отделено от закрывающей скобки только переводом строки: вставляем
    // «,<CRLF>поле» перед этим переводом, иначе текст не совпадёт с её.
    std::size_t insertAt = listEnd - 1;
    if (listEnd >= 3 && result[listEnd - 2] == u'\n' && result[listEnd - 3] == u'\r') {
        insertAt = listEnd - 3;
    } else if (insertAt >= 2 && result[insertAt - 1] == u'\n' &&
               result[insertAt - 2] == u'\r') {
        insertAt -= 2;
    }
    const std::u16string fieldText =
        field.compositeReference
            ? u",\r\n{\"" + field.name + u"\",0,\r\n" + typeText + u",\"\",0}"
            : u",\r\n{\"" + field.name + u"\",0,\r\n{1,\r\n" + typeText +
                  u"\r\n},\"\",0}";
    result.insert(insertAt, fieldText);
    result.replace(countStart, i - countStart, number(count + 1));
    return result;
}

std::optional<std::u16string> removeSchemaFieldByName(std::u16string_view schema,
                                                      std::u16string_view tableName,
                                                      const std::u16string& fieldName,
                                                      std::u16string* error) {
    const std::u16string header = u"{\"" + std::u16string(tableName) + u"\",";
    const std::size_t start = schema.find(header);
    if (start == std::u16string_view::npos) {
        setError(error, u"В DBSCHEMA нет таблицы " + std::u16string(tableName));
        return std::nullopt;
    }
    std::size_t i = start + 1;
    for (int skip = 0; skip < 4; ++skip) {
        if (!skipValue(schema, i)) {
            setError(error, u"Не удалось разобрать заголовок таблицы Reference" +
                                std::u16string(tableName));
            return std::nullopt;
        }
        while (i < schema.size() && (schema[i] == u',' || schema[i] == u'\r' ||
                                     schema[i] == u'\n' || schema[i] == u' ')) {
            ++i;
        }
    }
    if (i >= schema.size() || schema[i] != u'{') {
        setError(error, u"Не удалось найти список полей Reference" + std::u16string(tableName));
        return std::nullopt;
    }
    const std::size_t countStart = i + 1;
    std::size_t countEnd = countStart;
    std::uint32_t count = 0;
    while (countEnd < schema.size() && schema[countEnd] >= u'0' && schema[countEnd] <= u'9') {
        count = count * 10 + static_cast<std::uint32_t>(schema[countEnd] - u'0');
        ++countEnd;
    }
    if (countEnd == countStart) {
        setError(error, u"Не удалось прочитать число полей Reference" + std::u16string(tableName));
        return std::nullopt;
    }
    std::size_t cursor = countEnd;
    std::size_t foundStart = std::u16string_view::npos;
    std::size_t foundEnd = std::u16string_view::npos;
    for (std::uint32_t k = 0; k < count; ++k) {
        while (cursor < schema.size() && (schema[cursor] == u',' || schema[cursor] == u'\r' ||
                                          schema[cursor] == u'\n' || schema[cursor] == u' ')) {
            ++cursor;
        }
        const std::size_t entryStart = cursor;
        if (!skipValue(schema, cursor)) {
            setError(error, u"Список полей Reference" + std::u16string(tableName) + u" не разобран");
            return std::nullopt;
        }
        const std::u16string prefix = u"{\"" + fieldName + u"\",";
        if (std::u16string_view(schema).substr(entryStart, cursor - entryStart).rfind(prefix, 0) ==
            0) {
            foundStart = entryStart;
            foundEnd = cursor;
            break;
        }
    }
    if (foundStart == std::u16string_view::npos) {
        setError(error, u"В DBSCHEMA нет поля " + fieldName + u" у Reference" +
                            std::u16string(tableName));
        return std::nullopt;
    }

    std::u16string result(schema);
    std::size_t eraseEnd = foundEnd;
    // Разделитель: запятая после элемента, иначе — перед ним.
    std::size_t after = eraseEnd;
    while (after < result.size() &&
           (result[after] == u' ' || result[after] == u'\r' || result[after] == u'\n')) {
        ++after;
    }
    std::size_t eraseStart = foundStart;
    if (after < result.size() && result[after] == u',') {
        eraseEnd = after + 1;
        while (eraseEnd < result.size() &&
               (result[eraseEnd] == u'\r' || result[eraseEnd] == u'\n')) {
            ++eraseEnd;
        }
    } else {
        std::size_t before = eraseStart;
        while (before > 0 && (result[before - 1] == u' ' || result[before - 1] == u'\r' ||
                              result[before - 1] == u'\n')) {
            --before;
        }
        if (before > 0 && result[before - 1] == u',') {
            eraseStart = before - 1;
        }
    }
    result.erase(eraseStart, eraseEnd - eraseStart);
    result.replace(countStart, countEnd - countStart, number(count > 0 ? count - 1 : 0));
    return result;
}

std::optional<std::uint32_t> maxDbNamesField(std::u16string_view names) {
    std::uint32_t max = 0;
    bool found = false;
    std::size_t pos = 0;
    const std::u16string marker = u"\"Fld\",";
    while ((pos = names.find(marker, pos)) != std::u16string_view::npos) {
        std::size_t i = pos + marker.size();
        std::uint32_t value = 0;
        bool digits = false;
        while (i < names.size() && names[i] >= u'0' && names[i] <= u'9') {
            value = value * 10 + static_cast<std::uint32_t>(names[i] - u'0');
            digits = true;
            ++i;
        }
        if (digits) {
            max = std::max(max, value);
            found = true;
        }
        pos = i;
    }
    return found ? std::optional<std::uint32_t>(max) : std::nullopt;
}

std::optional<std::u16string> addDbNamesField(std::u16string_view names,
                                              const std::u16string& fieldGuid,
                                              std::uint32_t fieldNumber, std::u16string* error) {
    if (fieldGuid.empty()) {
        setError(error, u"Не указан GUID поля");
        return std::nullopt;
    }
    // Заголовок DBNames: `{<всего>,\r\n{<объектов>,\r\n...`.
    if (names.size() < 4 || names[0] != u'{') {
        setError(error, u"Текст DBNames не опознан");
        return std::nullopt;
    }
    std::size_t i = 1;
    const std::size_t totalStart = i;
    while (i < names.size() && names[i] >= u'0' && names[i] <= u'9') {
        ++i;
    }
    if (i == totalStart) {
        setError(error, u"В DBNames нет счётчика записей");
        return std::nullopt;
    }
    std::uint32_t total = 0;
    for (std::size_t k = totalStart; k < i; ++k) {
        total = total * 10 + static_cast<std::uint32_t>(names[k] - u'0');
    }
    std::u16string result(names);
    result.replace(totalStart, i - totalStart, number(total + 1));

    // Второй счётчик — число объектов; сдвигаем его так же.
    std::size_t second = result.find(u'{', 1);
    if (second == std::u16string::npos) {
        setError(error, u"В DBNames нет списка объектов");
        return std::nullopt;
    }
    ++second;
    const std::size_t objectsStart = second;
    while (second < result.size() && result[second] >= u'0' && result[second] <= u'9') {
        ++second;
    }
    if (second == objectsStart) {
        setError(error, u"В DBNames нет счётчика объектов");
        return std::nullopt;
    }
    std::uint32_t objects = 0;
    for (std::size_t k = objectsStart; k < second; ++k) {
        objects = objects * 10 + static_cast<std::uint32_t>(result[k] - u'0');
    }
    result.replace(objectsStart, second - objectsStart, number(objects + 1));

    // Запись поля — в конец списка объектов: текст кончается парой `}\r\n}`,
    // где первая скобка закрывает список, вторая — сам файл.
    const std::size_t close = result.rfind(u"}\r\n}");
    if (close == std::u16string::npos) {
        setError(error, u"Список DBNames не закрыт");
        return std::nullopt;
    }
    const std::u16string entry = u",\r\n{" + fieldGuid + u",\"Fld\"," + number(fieldNumber) + u"}";
    result.insert(close, entry);
    return result;
}

std::optional<std::u16string> addSchemaField(std::u16string_view schema,
                                             std::uint32_t tableNumber,
                                             const TableFieldDraft& field,
                                             std::u16string* error) {
    return addSchemaFieldByName(schema, u"Reference" + number(tableNumber), field, error);
}

std::optional<std::u16string> removeSchemaField(std::u16string_view schema,
                                                std::uint32_t tableNumber,
                                                const std::u16string& fieldName,
                                                std::u16string* error) {
    return removeSchemaFieldByName(schema, u"Reference" + number(tableNumber), fieldName,
                                   error);
}

} // namespace v8::metadata
