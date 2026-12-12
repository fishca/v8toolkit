#include "v8/bsl/value.h"

#include <string>

#include "v8/base/string_utils.h"

namespace v8::bsl {
namespace {

bool isLeapYear(int year) {
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

int daysInMonth(int year, int month) {
    switch (month) {
    case 1:
    case 3:
    case 5:
    case 7:
    case 8:
    case 10:
    case 12:
        return 31;
    case 4:
    case 6:
    case 9:
    case 11:
        return 30;
    case 2:
        return isLeapYear(year) ? 29 : 28;
    default:
        return 0;
    }
}

int digitAt(std::u16string_view text, std::size_t index) {
    return static_cast<int>(text[index] - u'0');
}

std::u16string pad(int value, int width) {
    std::string text = std::to_string(value);
    while (static_cast<int>(text.size()) < width) {
        text.insert(text.begin(), '0');
    }
    return std::u16string(text.begin(), text.end());
}

} // namespace

std::optional<Date> Date::parseLiteral(std::u16string_view text) {
    // Разделители платформенной записи (`-`, `:`, `,`, `T`, пробел) значимых
    // цифр не добавляют: `'20231231'`, `'2023-12-31'` и `'2023,12,31'` —
    // одна и та же дата.  Измеренные формы корпуса — 8, 12 и 14 цифр
    // (ADR-0194); 12 цифр — без секунд.
    std::u16string digits;
    digits.reserve(text.size());
    for (const char16_t ch : text) {
        if (ch >= u'0' && ch <= u'9') {
            digits.push_back(ch);
        }
    }
    const std::u16string_view compact = digits;
    if (compact.size() != 8 && compact.size() != 12 && compact.size() != 14) {
        return std::nullopt;
    }

    Date date;
    date.year = digitAt(compact, 0) * 1000 + digitAt(compact, 1) * 100 +
                digitAt(compact, 2) * 10 + digitAt(compact, 3);
    date.month = digitAt(compact, 4) * 10 + digitAt(compact, 5);
    date.day = digitAt(compact, 6) * 10 + digitAt(compact, 7);
    if (compact.size() >= 12) {
        date.hour = digitAt(compact, 8) * 10 + digitAt(compact, 9);
        date.minute = digitAt(compact, 10) * 10 + digitAt(compact, 11);
    }
    if (compact.size() == 14) {
        date.second = digitAt(compact, 12) * 10 + digitAt(compact, 13);
    }

    if (date.year < 1 || date.month < 1 || date.month > 12) {
        return std::nullopt;
    }
    if (date.day < 1 || date.day > daysInMonth(date.year, date.month)) {
        return std::nullopt;
    }
    if (date.hour < 0 || date.hour > 23 || date.minute < 0 || date.minute > 59 || date.second < 0 ||
        date.second > 59) {
        return std::nullopt;
    }
    return date;
}

std::u16string Date::toString() const {
    std::u16string result;
    result += pad(day, 2);
    result.push_back(u'.');
    result += pad(month, 2);
    result.push_back(u'.');
    result += pad(year, 4);
    result.push_back(u' ');
    result += pad(hour, 2);
    result.push_back(u':');
    result += pad(minute, 2);
    result.push_back(u':');
    result += pad(second, 2);
    return result;
}

Value::Value() : data_(std::monostate{}) {}

Value Value::undefined() {
    return Value();
}

Value Value::null() {
    Value value;
    value.data_ = NullTag{};
    return value;
}

Value Value::boolean(bool flag) {
    Value value;
    value.data_ = flag;
    return value;
}

Value Value::number(base::Decimal numberValue) {
    Value value;
    value.data_ = std::move(numberValue);
    return value;
}

Value Value::string(std::u16string text) {
    Value value;
    value.data_ = std::move(text);
    return value;
}

Value Value::date(Date dateValue) {
    Value value;
    value.data_ = dateValue;
    return value;
}

Value Value::array(ArrayPtr arrayValue) {
    Value value;
    value.data_ = std::move(arrayValue);
    return value;
}

Value Value::structure(StructurePtr structureValue) {
    Value value;
    value.data_ = std::move(structureValue);
    return value;
}

Value::Type Value::type() const {
    switch (data_.index()) {
    case 0:
        return Type::Undefined;
    case 1:
        return Type::Null;
    case 2:
        return Type::Boolean;
    case 3:
        return Type::Number;
    case 4:
        return Type::String;
    case 5:
        return Type::Date;
    case 6:
        return Type::Array;
    case 7:
        return Type::Structure;
    default:
        return Type::Undefined;
    }
}

bool Value::asBoolean() const {
    return std::get<bool>(data_);
}

const base::Decimal& Value::asNumber() const {
    return std::get<base::Decimal>(data_);
}

const std::u16string& Value::asString() const {
    return std::get<std::u16string>(data_);
}

const Date& Value::asDate() const {
    return std::get<Date>(data_);
}

ArrayPtr Value::asArray() const {
    return std::get<ArrayPtr>(data_);
}

StructurePtr Value::asStructure() const {
    return std::get<StructurePtr>(data_);
}

std::u16string Value::typeName() const {
    switch (type()) {
    case Type::Undefined:
        return u"Неопределено";
    case Type::Null:
        return u"NULL";
    case Type::Boolean:
        return u"Булево";
    case Type::Number:
        return u"Число";
    case Type::String:
        return u"Строка";
    case Type::Date:
        return u"Дата";
    case Type::Array:
        return u"Массив";
    case Type::Structure:
        return u"Структура";
    }
    return u"Неизвестный тип";
}

std::u16string Value::toString() const {
    switch (type()) {
    case Type::Undefined:
        return u"Неопределено";
    case Type::Null:
        return u"NULL";
    case Type::Boolean:
        return asBoolean() ? u"Да" : u"Нет";
    case Type::Number:
        return asNumber().toString();
    case Type::String:
        return asString();
    case Type::Date:
        return asDate().toString();
    case Type::Array:
        return u"Массив";
    case Type::Structure:
        return u"Структура";
    }
    return {};
}

const Value* Structure::find(std::u16string_view key) const {
    for (const auto& field : fields) {
        if (base::equalsIgnoreCase(field.first, key)) {
            return &field.second;
        }
    }
    return nullptr;
}

Value* Structure::find(std::u16string_view key) {
    for (auto& field : fields) {
        if (base::equalsIgnoreCase(field.first, key)) {
            return &field.second;
        }
    }
    return nullptr;
}

void Structure::set(std::u16string key, Value value) {
    if (Value* existing = find(key); existing != nullptr) {
        *existing = std::move(value);
        return;
    }
    fields.emplace_back(std::move(key), std::move(value));
}

} // namespace v8::bsl
