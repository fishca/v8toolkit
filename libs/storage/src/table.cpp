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

    std::uint32_t dataBlock = 0;
    std::uint32_t blobBlock = 0;
    if (root.children[5].isList() && root.children[5].children.size() >= 4) {
        parseUnsigned(root.children[5].children[1].value, dataBlock);
        parseUnsigned(root.children[5].children[2].value, blobBlock);
        // The third number is the index file; reading rows does not need it.
    }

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

bool Table::readRecord(std::uint32_t index, Record& record, std::u16string* error) const {
    if (!data_file_) {
        return setError(error, u"У таблицы " + name_ + u" нет файла данных");
    }
    if (index >= record_count_) {
        return setError(error, u"Запись " + ascii(std::to_string(index)) +
                                   u" за пределами таблицы " + name_);
    }
    std::vector<std::uint8_t> raw(record_length_);
    if (!data_file_->readAt(static_cast<std::uint64_t>(index) * record_length_, raw, error)) {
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

} // namespace v8::storage
