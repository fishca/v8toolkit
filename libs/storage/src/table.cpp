#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "object_reader.h"
#include "text_format.h"
#include "v8/base/decimal.h"
#include "v8/base/string_utils.h"
#include "v8/storage/bytes.h"
#include "v8/storage/database.h"

namespace v8::storage {
namespace {

using internal::TextNode;

bool setError(std::u16string* error, std::u16string text) {
    if (error != nullptr) {
        *error = std::move(text);
    }
    return false;
}

std::u16string ascii(std::string_view text) {
    return std::u16string(text.begin(), text.end());
}

/// Width of the payload of a field (without the NULL flag byte).
std::uint32_t payloadSize(FieldType type, std::uint32_t length) {
    switch (type) {
    case FieldType::Binary:
        return length;
    case FieldType::Boolean:
        return 1;
    case FieldType::Number:
        return (length + 2) / 2;
    case FieldType::FixedString:
        return length * 2;
    case FieldType::VariableString:
        return length * 2 + 2;
    case FieldType::Version:
        return 16;
    case FieldType::Version8:
        return 8;
    case FieldType::Memo:
    case FieldType::Text:
    case FieldType::Image:
        return 8;
    case FieldType::DateTime:
        return 7;
    case FieldType::VarBinary:
        return length + 2;
    case FieldType::Unknown:
        return 0;
    }
    return 0;
}

FieldType typeFromCode(std::string_view code) {
    if (code == "B") return FieldType::Binary;
    if (code == "L") return FieldType::Boolean;
    if (code == "N") return FieldType::Number;
    if (code == "NC") return FieldType::FixedString;
    if (code == "NVC") return FieldType::VariableString;
    if (code == "RV") return FieldType::Version;
    if (code == "NT") return FieldType::Memo;
    if (code == "T") return FieldType::Text;
    if (code == "I") return FieldType::Image;
    if (code == "DT" || code == "D") return FieldType::DateTime;
    if (code == "VB") return FieldType::VarBinary;
    return FieldType::Unknown;
}

bool parseUnsigned(std::string_view text, std::uint32_t& out) {
    if (text.empty()) {
        return false;
    }
    std::uint64_t value = 0;
    for (const char ch : text) {
        if (ch < '0' || ch > '9') {
            return false;
        }
        value = value * 10 + static_cast<std::uint64_t>(ch - '0');
        if (value > 0xFFFFFFFFull) {
            return false;
        }
    }
    out = static_cast<std::uint32_t>(value);
    return true;
}

bool endsWithIgnoreCase(std::u16string_view text, std::u16string_view suffix) {
    if (text.size() < suffix.size()) {
        return false;
    }
    return base::equalsIgnoreCase(text.substr(text.size() - suffix.size()), suffix);
}

std::u16string numberText(std::span<const std::uint8_t> data, std::uint32_t length,
                          std::uint32_t precision, bool* fitsDecimal, base::Decimal* value) {
    if (fitsDecimal != nullptr) {
        *fitsDecimal = false;
    }
    if (length == 0 || data.empty()) {
        return u"0";
    }

    const bool negative = (data[0] >> 4) == 0;
    std::vector<std::uint8_t> digits;
    digits.reserve(length);
    digits.push_back(data[0] & 0x0F);
    for (std::size_t i = 1; i < data.size() && digits.size() < length; ++i) {
        digits.push_back(data[i] >> 4);
        if (digits.size() < length) {
            digits.push_back(data[i] & 0x0F);
        }
    }
    while (digits.size() < length) {
        digits.push_back(0);
    }
    for (const std::uint8_t digit : digits) {
        if (digit > 9) {
            return u"0"; // damaged packed decimal
        }
    }

    const std::size_t integerSize = length > precision ? length - precision : 0;
    std::size_t firstSignificant = 0;
    while (firstSignificant < integerSize && digits[firstSignificant] == 0) {
        ++firstSignificant;
    }
    std::u16string integerPart;
    for (std::size_t i = firstSignificant; i < integerSize; ++i) {
        integerPart.push_back(static_cast<char16_t>(u'0' + digits[i]));
    }
    if (integerPart.empty()) {
        integerPart = u"0";
    }

    std::u16string fraction;
    if (precision > 0 && integerSize < digits.size()) {
        std::size_t last = digits.size();
        while (last > integerSize && digits[last - 1] == 0) {
            --last;
        }
        for (std::size_t i = integerSize; i < last; ++i) {
            fraction.push_back(static_cast<char16_t>(u'0' + digits[i]));
        }
    }

    std::u16string text;
    const bool isZero = integerPart == u"0" && fraction.empty();
    if (negative && !isZero) {
        text.push_back(u'-');
    }
    text += integerPart;
    if (!fraction.empty()) {
        text.push_back(u'.');
        text += fraction;
    }

    if (fitsDecimal != nullptr && value != nullptr) {
        if (auto parsed = base::Decimal::parse(text)) {
            *value = *parsed;
            *fitsDecimal = true;
        }
    }
    return text;
}

std::u16string dateText(std::span<const std::uint8_t> data) {
    if (data.size() < 7) {
        return {};
    }
    std::array<int, 14> digits{};
    for (std::size_t i = 0; i < 7; ++i) {
        digits[i * 2] = data[i] >> 4;
        digits[i * 2 + 1] = data[i] & 0x0F;
        if (digits[i * 2] > 9 || digits[i * 2 + 1] > 9) {
            return {};
        }
    }
    const bool allZero = std::all_of(digits.begin(), digits.end(), [](int d) { return d == 0; });
    if (allZero) {
        return {}; // 1C's empty date
    }
    const int year = digits[0] * 1000 + digits[1] * 100 + digits[2] * 10 + digits[3];
    const int month = digits[4] * 10 + digits[5];
    const int day = digits[6] * 10 + digits[7];
    const int hour = digits[8] * 10 + digits[9];
    const int minute = digits[10] * 10 + digits[11];
    const int second = digits[12] * 10 + digits[13];

    auto pad2 = [](int value) {
        std::u16string text;
        text.push_back(static_cast<char16_t>(u'0' + value / 10));
        text.push_back(static_cast<char16_t>(u'0' + value % 10));
        return text;
    };
    std::u16string text;
    text += pad2(day);
    text.push_back(u'.');
    text += pad2(month);
    text.push_back(u'.');
    text += std::u16string(1, static_cast<char16_t>(u'0' + year / 1000));
    text += std::u16string(1, static_cast<char16_t>(u'0' + year / 100 % 10));
    text += std::u16string(1, static_cast<char16_t>(u'0' + year / 10 % 10));
    text += std::u16string(1, static_cast<char16_t>(u'0' + year % 10));
    text.push_back(u' ');
    text += pad2(hour);
    text.push_back(u':');
    text += pad2(minute);
    text.push_back(u':');
    text += pad2(second);
    return text;
}

std::u16string guidText(std::span<const std::uint8_t> data) {
    if (data.size() < 16) {
        return {};
    }
    std::array<std::uint8_t, 16> reversed{};
    for (std::size_t i = 0; i < 16; ++i) {
        reversed[i] = data[15 - i];
    }
    const std::u16string hex = toHexLower(reversed);
    std::u16string text;
    text.reserve(36);
    const std::array<std::size_t, 4> dashes{8, 12, 16, 20};
    std::size_t dash = 0;
    for (std::size_t i = 0; i < hex.size(); ++i) {
        if (dash < dashes.size() && i == dashes[dash]) {
            text.push_back(u'-');
            ++dash;
        }
        text.push_back(hex[i]);
    }
    return text;
}

std::u16string versionText(std::span<const std::uint8_t> data, std::size_t words) {
    std::u16string text;
    for (std::size_t i = 0; i < words && (i + 1) * 4 <= data.size(); ++i) {
        if (!text.empty()) {
            text.push_back(u':');
        }
        const auto value = ByteReader::u32At(data, i * 4);
        const std::string digits = std::to_string(value);
        text += ascii(digits);
    }
    return text;
}

// --- Encoding of command-line values (write layer) -------------------------

bool isNullText(std::u16string_view text) {
    return base::equalsIgnoreCase(base::trim(text), u"null");
}

bool parseBooleanText(std::u16string_view text, bool* value) {
    const std::u16string trimmed = base::trim(text);
    if (base::equalsIgnoreCase(trimmed, u"true") || base::equalsIgnoreCase(trimmed, u"1") ||
        base::equalsIgnoreCase(trimmed, u"истина") || base::equalsIgnoreCase(trimmed, u"да")) {
        *value = true;
        return true;
    }
    if (base::equalsIgnoreCase(trimmed, u"false") || base::equalsIgnoreCase(trimmed, u"0") ||
        base::equalsIgnoreCase(trimmed, u"ложь") || base::equalsIgnoreCase(trimmed, u"нет")) {
        *value = false;
        return true;
    }
    return false;
}

/// Packed decimal (BCD): the first byte holds the sign in its high nibble
/// (non-zero means "+") and the first digit in the low nibble, then two digits
/// per byte.  Values are left-padded with zeros to `length` digits.
bool encodeNumberText(std::u16string_view text, std::uint32_t length, std::uint32_t precision,
                      std::span<std::uint8_t> out, std::u16string* error) {
    std::size_t index = 0;
    while (index < text.size() && (text[index] == u' ' || text[index] == u'\t')) {
        ++index;
    }
    bool negative = false;
    if (index < text.size() && (text[index] == u'-' || text[index] == u'+')) {
        negative = text[index] == u'-';
        ++index;
    }
    std::u16string integerPart;
    std::u16string fractionPart;
    bool seenDot = false;
    for (; index < text.size(); ++index) {
        const char16_t ch = text[index];
        if (ch == u'.' || ch == u',') {
            if (seenDot) {
                return setError(error, u"В числе две десятичные точки: " + std::u16string(text));
            }
            seenDot = true;
            continue;
        }
        if (ch < u'0' || ch > u'9') {
            return setError(error, u"Ожидалось число: " + std::u16string(text));
        }
        (seenDot ? fractionPart : integerPart).push_back(ch);
    }
    std::size_t firstSignificant = 0;
    while (firstSignificant < integerPart.size() && integerPart[firstSignificant] == u'0') {
        ++firstSignificant;
    }
    integerPart.erase(0, firstSignificant);
    while (!fractionPart.empty() && fractionPart.back() == u'0') {
        fractionPart.pop_back();
    }
    if (integerPart.empty() && fractionPart.empty()) {
        integerPart = u"0";
    }

    const std::size_t integerDigits = length > precision ? length - precision : 0;
    if (integerPart.size() > integerDigits) {
        return setError(error, u"Целая часть числа не помещается в поле (" +
                                   ascii(std::to_string(integerDigits)) + u" цифр)");
    }
    if (fractionPart.size() > precision) {
        return setError(error, u"Слишком много знаков после запятой для поля (" +
                                   ascii(std::to_string(precision)) + u")");
    }
    std::vector<std::uint8_t> digits;
    digits.reserve(length);
    for (std::size_t i = integerPart.size(); i < integerDigits; ++i) {
        digits.push_back(0);
    }
    for (const char16_t ch : integerPart) {
        digits.push_back(static_cast<std::uint8_t>(ch - u'0'));
    }
    for (const char16_t ch : fractionPart) {
        digits.push_back(static_cast<std::uint8_t>(ch - u'0'));
    }
    while (digits.size() < length) {
        digits.push_back(0);
    }

    if (out.empty()) {
        return setError(error, u"Поле для числа имеет нулевой размер");
    }
    const std::uint8_t sign = negative ? 0 : 1;
    out[0] = static_cast<std::uint8_t>((sign << 4) | digits[0]);
    std::size_t digitIndex = 1;
    for (std::size_t byte = 1; byte < out.size(); ++byte) {
        const std::uint8_t high =
            digitIndex < digits.size() ? digits[digitIndex++] : std::uint8_t{0};
        const std::uint8_t low =
            digitIndex < digits.size() ? digits[digitIndex++] : std::uint8_t{0};
        out[byte] = static_cast<std::uint8_t>((high << 4) | low);
    }
    return true;
}

bool appendNumber(std::u16string& text, int value, int width) {
    std::string digits = std::to_string(value);
    while (static_cast<int>(digits.size()) < width) {
        digits.insert(digits.begin(), '0');
    }
    if (static_cast<int>(digits.size()) > width) {
        return false;
    }
    text.append(digits.begin(), digits.end());
    return true;
}

/// Packed date and time: fourteen decimal digits yyyymmddhhmmss, two per byte
/// without a sign, zeroes mean "no date".
bool encodeDateTimeText(std::u16string_view text, std::span<std::uint8_t> out,
                        std::u16string* error) {
    std::fill(out.begin(), out.end(), std::uint8_t{0});
    if (base::trim(text).empty()) {
        return true;
    }
    const std::u16string trimmed = base::trim(text);
    std::u16string datePart;
    std::u16string timePart;
    const std::size_t space = trimmed.find(u' ');
    if (space == std::u16string::npos) {
        datePart = trimmed;
    } else {
        datePart = trimmed.substr(0, space);
        timePart = trimmed.substr(space + 1);
    }

    int year = 0;
    int month = 0;
    int day = 0;
    auto parsePart = [](std::u16string_view part, int* value) {
        if (part.empty() || part.size() > 4) {
            return false;
        }
        int result = 0;
        for (const char16_t ch : part) {
            if (ch < u'0' || ch > u'9') {
                return false;
            }
            result = result * 10 + static_cast<int>(ch - u'0');
        }
        *value = result;
        return true;
    };
    auto split = [](std::u16string_view text, char16_t separator,
                    std::vector<std::u16string>& out) {
        std::size_t start = 0;
        while (true) {
            const std::size_t position = text.find(separator, start);
            if (position == std::u16string_view::npos) {
                out.emplace_back(text.substr(start));
                return;
            }
            out.emplace_back(text.substr(start, position - start));
            start = position + 1;
        }
    };

    std::vector<std::u16string> dateParts;
    if (datePart.find(u'.') != std::u16string::npos) {
        split(datePart, u'.', dateParts);
        if (dateParts.size() != 3 || !parsePart(dateParts[0], &day) ||
            !parsePart(dateParts[1], &month) || !parsePart(dateParts[2], &year)) {
            return setError(error, u"Ожидалась дата ДД.ММ.ГГГГ: " + std::u16string(text));
        }
    } else {
        split(datePart, u'-', dateParts);
        if (dateParts.size() != 3 || !parsePart(dateParts[0], &year) ||
            !parsePart(dateParts[1], &month) || !parsePart(dateParts[2], &day)) {
            return setError(error, u"Ожидалась дата ГГГГ-ММ-ДД: " + std::u16string(text));
        }
    }

    int hour = 0;
    int minute = 0;
    int second = 0;
    if (!timePart.empty()) {
        std::vector<std::u16string> timeParts;
        split(timePart, u':', timeParts);
        if (timeParts.size() < 2 || timeParts.size() > 3 ||
            !parsePart(timeParts[0], &hour) || !parsePart(timeParts[1], &minute) ||
            (timeParts.size() == 3 && !parsePart(timeParts[2], &second))) {
            return setError(error, u"Ожидалось время ЧЧ:ММ[:СС]: " + std::u16string(text));
        }
    }
    if (year < 1 || year > 9999 || month < 1 || month > 12 || day < 1 || day > 31 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) {
        return setError(error, u"Дата или время вне допустимого диапазона: " +
                                   std::u16string(text));
    }

    std::u16string digits;
    if (!appendNumber(digits, year, 4) || !appendNumber(digits, month, 2) ||
        !appendNumber(digits, day, 2) || !appendNumber(digits, hour, 2) ||
        !appendNumber(digits, minute, 2) || !appendNumber(digits, second, 2)) {
        return setError(error, u"Не удалось разобрать дату: " + std::u16string(text));
    }
    for (std::size_t i = 0; i < 7 && i * 2 + 1 < digits.size(); ++i) {
        const std::uint8_t high = static_cast<std::uint8_t>(digits[i * 2] - u'0');
        const std::uint8_t low = static_cast<std::uint8_t>(digits[i * 2 + 1] - u'0');
        out[i] = static_cast<std::uint8_t>((high << 4) | low);
    }
    return true;
}

/// Version counters ("a:b:c:d" for RV, "a:b" for the hidden VERSION8 field).
bool encodeVersionText(std::u16string_view text, std::size_t words,
                       std::span<std::uint8_t> out, std::u16string* error) {
    std::fill(out.begin(), out.end(), std::uint8_t{0});
    const std::u16string trimmed = base::trim(text);
    if (trimmed.empty()) {
        return true;
    }
    std::vector<std::uint32_t> values;
    std::size_t start = 0;
    while (true) {
        const std::size_t position = trimmed.find(u':', start);
        std::u16string part = position == std::u16string::npos
                                  ? trimmed.substr(start)
                                  : trimmed.substr(start, position - start);
        values.push_back(0);
        if (!parseUnsigned(base::toUtf8(part), values.back())) {
            return setError(error, u"Ожидалась версия вида «1:2:3»: " + std::u16string(text));
        }
        if (position == std::u16string::npos) {
            break;
        }
        start = position + 1;
    }
    if (values.size() > words) {
        return setError(error, u"Слишком много чисел в версии: " + std::u16string(text));
    }
    for (std::size_t i = 0; i < values.size(); ++i) {
        ByteWriter::u32At(out, i * 4, values[i]);
    }
    return true;
}

bool encodeTextBytes(std::u16string_view text, std::span<std::uint8_t> out, bool variable,
                     std::uint32_t capacity, std::u16string* error) {
    if (text.size() > capacity) {
        return setError(error, u"Строка длиннее поля (" + ascii(std::to_string(capacity)) +
                                   u" символов)");
    }
    std::fill(out.begin(), out.end(), std::uint8_t{0});
    const std::size_t prefix = variable ? 2 : 0;
    if (variable) {
        ByteWriter::u16At(out, 0, static_cast<std::uint16_t>(text.size()));
    }
    std::size_t position = prefix;
    for (const char16_t ch : text) {
        out[position++] = static_cast<std::uint8_t>(ch & 0xFF);
        out[position++] = static_cast<std::uint8_t>(ch >> 8);
    }
    const std::size_t end = prefix + static_cast<std::size_t>(capacity) * 2;
    while (position + 1 < end) {
        out[position++] = 0x20;
        out[position++] = 0x00;
    }
    return true;
}

} // namespace

std::u16string fieldTypeName(FieldType type) {
    switch (type) {
    case FieldType::Binary: return u"двоичное";
    case FieldType::Boolean: return u"булево";
    case FieldType::Number: return u"число";
    case FieldType::FixedString: return u"строка фиксированная";
    case FieldType::VariableString: return u"строка";
    case FieldType::Version: return u"версия";
    case FieldType::Version8: return u"версия (служебная)";
    case FieldType::Memo: return u"memo";
    case FieldType::Text: return u"текст";
    case FieldType::Image: return u"изображение";
    case FieldType::DateTime: return u"дата";
    case FieldType::VarBinary: return u"двоичное переменное";
    case FieldType::Unknown: return u"неизвестно";
    }
    return u"неизвестно";
}

std::u16string fieldTypeCode(FieldType type) {
    switch (type) {
    case FieldType::Binary: return u"B";
    case FieldType::Boolean: return u"L";
    case FieldType::Number: return u"N";
    case FieldType::FixedString: return u"NC";
    case FieldType::VariableString: return u"NVC";
    case FieldType::Version: return u"RV";
    case FieldType::Version8: return u"8";
    case FieldType::Memo: return u"NT";
    case FieldType::Text: return u"T";
    case FieldType::Image: return u"I";
    case FieldType::DateTime: return u"DT";
    case FieldType::VarBinary: return u"VB";
    case FieldType::Unknown: return u"?";
    }
    return u"?";
}

Table::Table() = default;

Table::~Table() = default;

bool Table::initFromDescription(std::string_view descriptor, DatabaseFormat format,
                                const std::shared_ptr<PageFile>& file, std::u16string* error) {
    descriptor_ = base::fromUtf8(descriptor);
    std::u16string parseError;
    const auto parsed = internal::parseText(descriptor, &parseError);
    if (!parsed) {
        return setError(error, u"Ошибка разбора описания таблицы: " + parseError);
    }
    if (parsed->children.size() != 1 || !parsed->children[0].isList()) {
        return setError(error, u"Описание таблицы должно содержать один список");
    }
    const TextNode& root = parsed->children[0];
    if (root.children.size() < 6) {
        return setError(error, u"В описании таблицы меньше шести узлов");
    }
    if (!root.children[0].isString() && !root.children[0].isNumber()) {
        return setError(error, u"Имя таблицы в описании имеет неверный тип");
    }
    name_ = base::fromUtf8(root.children[0].value);

    const TextNode& fieldsNode = root.children[2];
    if (!fieldsNode.isList() || fieldsNode.children.empty()) {
        return setError(error, u"В описании таблицы нет списка полей");
    }
    if (fieldsNode.children[0].value != "Fields") {
        return setError(error, u"Ожидался узел Fields в описании таблицы");
    }

    std::vector<Field> fields;
    bool hasVersionField = false;
    for (std::size_t i = 1; i < fieldsNode.children.size(); ++i) {
        const TextNode& fieldNode = fieldsNode.children[i];
        if (!fieldNode.isList() || fieldNode.children.size() < 6) {
            return setError(error, u"Узел поля в описании таблицы имеет неверный формат");
        }
        Field field;
        field.name = base::fromUtf8(fieldNode.children[0].value);
        field.type = typeFromCode(fieldNode.children[1].value);
        if (field.type == FieldType::Unknown) {
            return setError(error, u"Неизвестный тип поля таблицы: " +
                                       base::fromUtf8(fieldNode.children[1].value));
        }
        field.nullable = fieldNode.children[2].value == "1";
        if (!parseUnsigned(fieldNode.children[3].value, field.length)) {
            return setError(error, u"Неверная длина поля таблицы: " + field.name);
        }
        if (!parseUnsigned(fieldNode.children[4].value, field.precision)) {
            return setError(error, u"Неверная точность поля таблицы: " + field.name);
        }
        field.caseSensitive = fieldNode.children[5].value == "CS";
        if (field.type == FieldType::Version) {
            hasVersionField = true;
        }
        if (field.type == FieldType::Binary && field.length == 16 &&
            (endsWithIgnoreCase(field.name, u"REF") || endsWithIgnoreCase(field.name, u"ID"))) {
            field.guid = true;
        }
        fields.push_back(std::move(field));
    }

    std::vector<IndexInfo> indexes;
    const TextNode& indexesNode = root.children[3];
    if (indexesNode.isList() && !indexesNode.children.empty() &&
        indexesNode.children[0].value == "Indexes") {
        for (std::size_t i = 1; i < indexesNode.children.size(); ++i) {
            const TextNode& indexNode = indexesNode.children[i];
            if (!indexNode.isList() || indexNode.children.size() < 2) {
                return setError(error, u"Узел индекса в описании таблицы имеет неверный формат");
            }
            IndexInfo info;
            info.name = base::fromUtf8(indexNode.children[0].value);
            info.unique = indexNode.children[1].value == "1";
            for (std::size_t j = 2; j < indexNode.children.size(); ++j) {
                const TextNode& keyField = indexNode.children[j];
                if (!keyField.isList() || keyField.children.empty()) {
                    return setError(error, u"Ключ индекса " + info.name +
                                               u" в описании таблицы имеет неверный формат");
                }
                info.fields.push_back(base::fromUtf8(keyField.children[0].value));
            }
            indexes.push_back(std::move(info));
        }
    }

    bool recordLock = false;
    if (root.children[4].isList() && root.children[4].children.size() >= 2) {
        recordLock = root.children[4].children[1].value == "1";
    }
    if (recordLock && !hasVersionField) {
        Field hidden;
        hidden.name = u"VERSION";
        hidden.type = FieldType::Version8;
        fields.push_back(std::move(hidden));
    }

    TableFiles files;
    if (root.children[5].isList() && root.children[5].children.size() >= 4) {
        parseUnsigned(root.children[5].children[1].value, files.data);
        parseUnsigned(root.children[5].children[2].value, files.blob);
        parseUnsigned(root.children[5].children[3].value, files.index);
    }
    const std::uint32_t dataBlock = files.data;
    const std::uint32_t blobBlock = files.blob;

    // Records start with the deleted flag; version fields always come first.
    std::uint32_t offset = 1;
    auto assignOffset = [&offset](Field& field) {
        field.size = (field.nullable ? 1u : 0u) + payloadSize(field.type, field.length);
        field.offset = offset;
        offset += field.size;
    };
    for (Field& field : fields) {
        if (field.type == FieldType::Version || field.type == FieldType::Version8) {
            assignOffset(field);
        }
    }
    for (Field& field : fields) {
        if (field.type != FieldType::Version && field.type != FieldType::Version8) {
            assignOffset(field);
        }
    }
    record_length_ = std::max(offset, 5u);

    if (dataBlock == 0) {
        return setError(error, u"В таблице " + name_ + u" отсутствует файл данных");
    }
    std::u16string objectError;
    data_file_ = ObjectReader::open(file, format, dataBlock, &objectError);
    if (!data_file_) {
        return setError(error, u"Таблица " + name_ + u": " + objectError);
    }
    const std::uint64_t dataLength = data_file_->length();
    if (record_length_ == 0 || dataLength % record_length_ != 0) {
        return setError(error, u"Длина файла данных таблицы " + name_ +
                                   u" не кратна длине записи");
    }
    const std::uint64_t recordCount = dataLength / record_length_;
    if (recordCount > 0xFFFFFFFFull) {
        return setError(error, u"Слишком много записей в таблице " + name_);
    }
    record_count_ = static_cast<std::uint32_t>(recordCount);

    if (blobBlock != 0) {
        blob_file_ = ObjectReader::open(file, format, blobBlock, &objectError);
        if (!blob_file_) {
            return setError(error, u"Таблица " + name_ + u": " + objectError);
        }
    }

    fields_ = std::move(fields);
    indexes_ = std::move(indexes);
    files_ = files;
    system_ = !name_.empty() && name_[0] != u'_';
    return true;
}

Value Table::decodeField(const Field& field, std::span<const std::uint8_t> record,
                         std::u16string*) const {
    std::size_t position = field.offset;
    if (position >= record.size()) {
        return {};
    }
    if (field.nullable) {
        if (record[position] == 0) {
            return {};
        }
        ++position;
    }
    std::span<const std::uint8_t> data = record.subspan(position);
    const std::size_t payload = field.size > (field.nullable ? 1u : 0u)
                                    ? field.size - (field.nullable ? 1u : 0u)
                                    : 0;
    if (data.size() > payload) {
        data = data.first(payload);
    }

    Value value;
    switch (field.type) {
    case FieldType::Boolean:
        if (!data.empty()) {
            value.kind = ValueKind::Boolean;
            value.boolean = data[0] != 0;
            value.text = value.boolean ? u"true" : u"false";
        }
        break;
    case FieldType::Number: {
        bool fits = false;
        base::Decimal number;
        value.text = numberText(data, field.length, field.precision, &fits, &number);
        value.kind = ValueKind::Number;
        value.hasNumber = fits;
        if (fits) {
            value.number = number;
        }
        break;
    }
    case FieldType::FixedString: {
        const std::size_t limit = std::min<std::size_t>(data.size(), field.length * 2);
        value.kind = ValueKind::String;
        value.text = decodeUtf16Le(data.first(limit));
        break;
    }
    case FieldType::VariableString: {
        if (data.size() >= 2) {
            const std::uint16_t length = ByteReader::u16At(data, 0);
            const std::size_t available = (data.size() - 2) / 2;
            const std::size_t count = std::min<std::size_t>(length, available);
            value.kind = ValueKind::String;
            value.text = decodeUtf16Le(data.subspan(2, count * 2));
        }
        break;
    }
    case FieldType::DateTime: {
        value.kind = ValueKind::DateTime;
        value.text = dateText(data);
        break;
    }
    case FieldType::Version: {
        value.kind = ValueKind::Version;
        value.text = versionText(data, 4);
        break;
    }
    case FieldType::Version8: {
        value.kind = ValueKind::Version;
        value.text = versionText(data, 2);
        break;
    }
    case FieldType::Memo:
    case FieldType::Text:
    case FieldType::Image: {
        if (data.size() >= 8) {
            value.blob.chunk = ByteReader::u32At(data, 0);
            value.blob.length = ByteReader::u32At(data, 4);
            value.kind = field.type == FieldType::Memo
                             ? ValueKind::Memo
                             : (field.type == FieldType::Text ? ValueKind::Text : ValueKind::Image);
            value.text = field.type == FieldType::Memo
                             ? u"{MEMO}"
                             : (field.type == FieldType::Text ? u"{TEXT}" : u"{IMAGE}");
        }
        break;
    }
    case FieldType::VarBinary: {
        if (data.size() >= 2) {
            const std::uint16_t length = ByteReader::u16At(data, 0);
            const std::size_t count = std::min<std::size_t>(length, data.size() - 2);
            value.kind = ValueKind::Binary;
            value.bytes.assign(data.begin() + 2, data.begin() + 2 + count);
        }
        break;
    }
    case FieldType::Binary: {
        if (field.guid && data.size() >= 16) {
            value.kind = ValueKind::Guid;
            value.text = guidText(data);
        } else {
            value.kind = ValueKind::Binary;
            value.bytes.assign(data.begin(), data.end());
        }
        break;
    }
    case FieldType::Unknown:
        break;
    }
    return value;
}

bool Table::readRecordRaw(std::uint32_t index, std::vector<std::uint8_t>& raw,
                          std::u16string* error) const {
    raw.clear();
    if (!data_file_) {
        return setError(error, u"У таблицы " + name_ + u" нет файла данных");
    }
    if (index >= record_count_) {
        return setError(error, u"Запись " + ascii(std::to_string(index)) +
                                   u" за пределами таблицы " + name_);
    }
    raw.resize(record_length_);
    return data_file_->readAt(static_cast<std::uint64_t>(index) * record_length_, raw, error);
}

bool Table::readRecord(std::uint32_t index, Record& record, std::u16string* error) const {
    std::vector<std::uint8_t> raw;
    if (!readRecordRaw(index, raw, error)) {
        return false;
    }
    record.deleted = raw[0] != 0;
    record.values.resize(fields_.size());
    for (std::size_t i = 0; i < fields_.size(); ++i) {
        record.values[i] = decodeField(fields_[i], raw, error);
    }
    return true;
}

bool Table::readBlob(const BlobRef& ref, std::vector<std::uint8_t>& out,
                     std::u16string* error) const {
    out.clear();
    if (ref.chunk == 0) {
        return true;
    }
    if (!blob_file_) {
        return setError(error, u"У таблицы " + name_ + u" нет файла BLOB-значений");
    }
    if (!blob_file_->readBlob(ref.chunk, ref.length, out, error)) {
        return false;
    }
    if (out.size() != ref.length) {
        return setError(error, u"Длина BLOB-значения таблицы " + name_ +
                                   u" не совпадает с записанной в строке");
    }
    return true;
}

const Field* Table::findField(std::u16string_view name) const {
    for (const Field& field : fields_) {
        if (base::equalsIgnoreCase(field.name, name)) {
            return &field;
        }
    }
    return nullptr;
}

bool Table::isFieldIndexed(std::u16string_view name) const {
    for (const IndexInfo& index : indexes_) {
        for (const std::u16string& keyField : index.fields) {
            if (base::equalsIgnoreCase(keyField, name)) {
                return true;
            }
        }
    }
    return false;
}

bool Table::encodeFieldText(const Field& field, std::u16string_view text,
                            std::span<std::uint8_t> record, std::u16string* error) const {
    if (static_cast<std::size_t>(field.offset) + field.size > record.size()) {
        return setError(error, u"Поле " + field.name + u" выходит за границы записи");
    }
    const std::size_t payloadBytes = field.size - (field.nullable ? 1u : 0u);
    std::span<std::uint8_t> payload =
        record.subspan(field.offset + (field.nullable ? 1u : 0u), payloadBytes);

    auto fail = [&](const std::u16string& message) {
        setError(error, u"Поле " + field.name + u": " + message);
        return false;
    };
    auto check = [&](bool ok, const std::u16string& inner) {
        return ok ? true : fail(inner);
    };

    if (field.nullable) {
        const bool nullValue = base::trim(text).empty() || isNullText(text);
        if (nullValue) {
            record[field.offset] = 0;
            std::u16string inner;
            if (field.type == FieldType::VariableString || field.type == FieldType::FixedString) {
                // The platform keeps the canonical empty string in the payload
                // of a NULL string: zero length and space padding.
                return check(encodeTextBytes(u"", payload, field.type == FieldType::VariableString,
                                             field.length, &inner), inner);
            }
            std::fill(payload.begin(), payload.end(), std::uint8_t{0});
            return true;
        }
        record[field.offset] = 1;
    }

    std::u16string inner;
    switch (field.type) {
    case FieldType::Boolean: {
        bool value = false;
        if (!parseBooleanText(text, &value)) {
            return fail(u"ожидалось логическое значение (true/false, 1/0)");
        }
        std::fill(payload.begin(), payload.end(), std::uint8_t{0});
        if (!payload.empty()) {
            payload[0] = value ? 1 : 0;
        }
        return true;
    }
    case FieldType::Number:
        return check(encodeNumberText(text, field.length, field.precision, payload, &inner), inner);
    case FieldType::FixedString:
        return check(encodeTextBytes(text, payload, false, field.length, &inner), inner);
    case FieldType::VariableString:
        return check(encodeTextBytes(text, payload, true, field.length, &inner), inner);
    case FieldType::DateTime:
        return check(encodeDateTimeText(text, payload, &inner), inner);
    case FieldType::Version:
        return check(encodeVersionText(text, 4, payload, &inner), inner);
    case FieldType::Version8:
        return check(encodeVersionText(text, 2, payload, &inner), inner);
    case FieldType::Binary: {
        std::fill(payload.begin(), payload.end(), std::uint8_t{0});
        const std::u16string trimmed = base::trim(text);
        if (trimmed.empty()) {
            return true;
        }
        const auto bytes = parseHexBytes(trimmed);
        if (!bytes) {
            return fail(u"ожидались шестнадцатеричные байты (0x…)");
        }
        if (bytes->size() > payload.size()) {
            return fail(u"двоичное значение длиннее поля (" +
                        ascii(std::to_string(payload.size())) + u" байт)");
        }
        std::copy(bytes->begin(), bytes->end(), payload.begin());
        return true;
    }
    case FieldType::VarBinary: {
        std::fill(payload.begin(), payload.end(), std::uint8_t{0});
        const std::u16string trimmed = base::trim(text);
        if (trimmed.empty()) {
            return true;
        }
        const auto bytes = parseHexBytes(trimmed);
        if (!bytes) {
            return fail(u"ожидались шестнадцатеричные байты (0x…)");
        }
        if (bytes->size() > payload.size() - 2) {
            return fail(u"двоичное значение длиннее поля");
        }
        ByteWriter::u16At(payload, 0, static_cast<std::uint16_t>(bytes->size()));
        std::copy(bytes->begin(), bytes->end(), payload.begin() + 2);
        return true;
    }
    case FieldType::Memo:
    case FieldType::Text:
    case FieldType::Image:
        return fail(u"это BLOB-поле: используйте команду putblob");
    case FieldType::Unknown:
        return fail(u"неизвестный тип поля");
    }
    return fail(u"неизвестный тип поля");
}

bool Table::encodeRecordText(
    const std::vector<std::pair<std::u16string, std::u16string>>& values,
    std::vector<std::uint8_t>& out, std::u16string* error) const {
    out.assign(record_length_, 0);
    std::span<std::uint8_t> record(out);
    // Default payload of every field: an empty string keeps its canonical form
    // (zero length plus space padding), other types stay zeroed.
    for (const Field& field : fields_) {
        if (field.type != FieldType::VariableString && field.type != FieldType::FixedString) {
            continue;
        }
        if (static_cast<std::size_t>(field.offset) + field.size > record.size()) {
            continue;
        }
        std::span<std::uint8_t> payload =
            record.subspan(field.offset + (field.nullable ? 1u : 0u),
                           field.size - (field.nullable ? 1u : 0u));
        std::u16string inner;
        if (!encodeTextBytes(u"", payload, field.type == FieldType::VariableString, field.length,
                             &inner)) {
            return setError(error, inner);
        }
    }
    for (const auto& [name, text] : values) {
        const Field* field = findField(name);
        if (field == nullptr) {
            return setError(error, u"В таблице " + name_ + u" нет поля " + name);
        }
        if (!encodeFieldText(*field, text, record, error)) {
            return false;
        }
    }
    return true;
}

} // namespace v8::storage
