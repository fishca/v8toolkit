#include "index_key.h"

#include <array>
#include <cstring>
#include <string_view>

#include "v8/base/string_utils.h"
#include "v8/storage/bytes.h"
#include "v8/storage/database.h"

namespace v8::storage {
namespace {

/// Alphabet of a character inside a string sort key.  Each alphabet has its
/// own weight table and a class-switch byte sequence.
enum class Alphabet { Default, Cyrillic, CyrillicExtended };

/// A single character code: 1-3 bytes plus the alphabet it belongs to.
struct CharCode {
    Alphabet alphabet = Alphabet::Default;
    std::array<std::uint8_t, 2> bytes{};
    std::size_t length = 0;
};

struct Weights {
    char16_t character;
    std::uint8_t weight;
};

/// Cyrillic letters encoded with one byte inside the basic Cyrillic alphabet.
constexpr Weights kCyrillic[] = {
    {u'а', 0x0A}, {u'б', 0x16}, {u'в', 0x18}, {u'г', 0x1A}, {u'д', 0x24},
    {u'е', 0x34}, {u'ж', 0x3A}, {u'з', 0x42}, {u'и', 0x5A}, {u'й', 0x66},
    {u'к', 0x6C}, {u'л', 0x7C}, {u'м', 0x8E}, {u'н', 0x94}, {u'о', 0xA4},
    {u'п', 0xAC}, {u'р', 0xB4}, {u'с', 0xBA}, {u'т', 0xC0}, {u'у', 0xCE},
    {u'ф', 0xDE}, {u'х', 0xE0}, {u'ц', 0xF8},
};

/// Cyrillic letters of the extended alphabet (also one byte per letter).
constexpr Weights kCyrillicExtended[] = {
    {u'ч', 0x0B}, {u'ш', 0x1F}, {u'щ', 0x23}, {u'ъ', 0x2B}, {u'ы', 0x2F},
    {u'ь', 0x33}, {u'э', 0x3B}, {u'ю', 0x3F}, {u'я', 0x45},
};

/// Punctuation and brackets, encoded by a class byte plus a weight byte.
struct MultiByteCode {
    char16_t character;
    std::uint8_t first;
    std::uint8_t second;
};

constexpr MultiByteCode kMultiByte[] = {
    {u'-', 0x06, 0x10},
    {u'_', 0x06, 0x0C},
    {u'"', 0x0A, 0x9B},
    {u'{', 0x0A, 0xB7},
    {u'}', 0x0A, 0xB9},
    {u'/', 0x0B, 0x67},
};

char16_t foldCase(char16_t ch) {
    if (ch >= u'А' && ch <= u'Я') {
        return static_cast<char16_t>(ch + (u'а' - u'А'));
    }
    if (ch == u'Ё') {
        return u'ё';
    }
    if (ch >= u'A' && ch <= u'Z') {
        return static_cast<char16_t>(ch + (u'a' - u'A'));
    }
    return ch;
}

bool lookupWeight(const Weights* table, std::size_t count, char16_t ch,
                  std::uint8_t& weight) {
    for (std::size_t i = 0; i < count; ++i) {
        if (table[i].character == ch) {
            weight = table[i].weight;
            return true;
        }
    }
    return false;
}

/// Returns false when the character has no verified code yet: writing an index
/// key with a guessed weight would corrupt the tree, so the caller must refuse.
bool encodeCharacter(char16_t ch, CharCode& code) {
    if (ch >= u'0' && ch <= u'9') {
        code = CharCode{Alphabet::Default, {static_cast<std::uint8_t>(0x12 + 2 * (ch - u'0')), 0}, 1};
        return true;
    }
    if ((ch >= u'a' && ch <= u'z') || (ch >= u'A' && ch <= u'Z')) {
        const char16_t lower = foldCase(ch);
        const std::uint8_t weight = static_cast<std::uint8_t>(0x27 + 2 * (lower - u'a'));
        code = CharCode{Alphabet::Default, {weight, 0}, 1};
        return true;
    }
    if (ch == u' ') {
        code = CharCode{Alphabet::Default, {0x04, 0}, 1};
        return true;
    }
    if (ch == u',') {
        code = CharCode{Alphabet::Default, {0x07, 0}, 1};
        return true;
    }
    if (ch == u'.') {
        code = CharCode{Alphabet::Default, {0x09, 0}, 1};
        return true;
    }
    for (const MultiByteCode& entry : kMultiByte) {
        if (entry.character == ch) {
            code = CharCode{Alphabet::Default, {entry.first, entry.second}, 2};
            return true;
        }
    }
    std::uint8_t weight = 0;
    if (lookupWeight(kCyrillic, std::size(kCyrillic), ch, weight)) {
        code = CharCode{Alphabet::Cyrillic, {weight, 0}, 1};
        return true;
    }
    if (lookupWeight(kCyrillic, std::size(kCyrillic), foldCase(ch), weight)) {
        code = CharCode{Alphabet::Cyrillic, {weight, 0}, 1};
        return true;
    }
    if (lookupWeight(kCyrillicExtended, std::size(kCyrillicExtended), ch, weight)) {
        code = CharCode{Alphabet::CyrillicExtended, {weight, 0}, 1};
        return true;
    }
    if (lookupWeight(kCyrillicExtended, std::size(kCyrillicExtended), foldCase(ch), weight)) {
        code = CharCode{Alphabet::CyrillicExtended, {weight, 0}, 1};
        return true;
    }
    return false;
}

void appendClassSwitch(Alphabet from, Alphabet to, std::vector<std::uint8_t>& out) {
    const auto push = [&out](std::uint8_t first, std::uint8_t second = 0, bool two = false) {
        out.push_back(first);
        if (two) {
            out.push_back(second);
        }
    };
    switch (from) {
    case Alphabet::Default:
        if (to == Alphabet::Cyrillic) {
            push(0x5C);
        } else {
            push(0x5D);
        }
        break;
    case Alphabet::Cyrillic:
        if (to == Alphabet::Default) {
            push(0x03);
        } else {
            push(0xFF, 0x5D, true);
        }
        break;
    case Alphabet::CyrillicExtended:
        if (to == Alphabet::Default) {
            push(0x03);
        } else {
            push(0x03);
            push(0x5C);
        }
        break;
    }
}

std::u16string ascii(std::string_view text) {
    return std::u16string(text.begin(), text.end());
}

std::u16string characterName(char16_t ch) {
    std::string utf8;
    if (ch < 0x80) {
        utf8.push_back(static_cast<char>(ch));
    } else {
        utf8 = "U+" + [&ch] {
            static const char digits[] = "0123456789ABCDEF";
            std::string text("0000");
            for (int i = 0; i < 4; ++i) {
                text[3 - i] = digits[(ch >> (4 * i)) & 0xF];
            }
            return text;
        }();
    }
    return base::fromUtf8(utf8);
}

bool encodeStringUnchecked(const char16_t* text, std::size_t length,
                           std::vector<std::uint8_t>& out, std::u16string* error) {
    out.clear();
    // Trailing spaces do not participate in string comparison.
    while (length > 0 && text[length - 1] == u' ') {
        --length;
    }
    if (length > 0xFFFF) {
        if (error != nullptr) {
            *error = u"Слишком длинная строка для ключа индекса";
        }
        return false;
    }
    out.reserve(length + length / 2 + 8);
    bool first = true;
    Alphabet current = Alphabet::Default;
    for (std::size_t i = 0; i < length; ++i) {
        CharCode code;
        if (!encodeCharacter(text[i], code)) {
            if (error != nullptr) {
                *error = u"Нет проверенного кода сортировки для символа " +
                         characterName(text[i]) +
                         u": такая строка не может быть записана в индексируемое поле";
            }
            return false;
        }
        if (first) {
            if (code.alphabet == Alphabet::Cyrillic) {
                out.push_back(0x5C);
            } else if (code.alphabet == Alphabet::CyrillicExtended) {
                out.push_back(0x5D);
            }
            first = false;
        } else if (code.alphabet != current) {
            appendClassSwitch(current, code.alphabet, out);
        }
        current = code.alphabet;
        for (std::size_t b = 0; b < code.length; ++b) {
            out.push_back(code.bytes[b]);
        }
    }
    // Terminator of the primary level.  For an empty string it is followed by
    // a single zero byte; otherwise by the string length plus a constant.
    out.push_back(0x01);
    if (length == 0) {
        out.push_back(0x00);
        return true;
    }
    // The length of the primary level is stored as one byte; values from 0x45
    // (a string of 65 characters) move the excess into a second byte.  A value
    // beyond one extra byte has not been observed and is refused.
    const std::uint32_t value = static_cast<std::uint32_t>(length) + 4;
    if (value < 0x45) {
        out.push_back(static_cast<std::uint8_t>(value));
        out.push_back(0x00);
        return true;
    }
    const std::uint32_t rest = value - 0x40;
    if (rest > 0xFF) {
        if (error != nullptr) {
            *error = u"Строка слишком длинная для ключа индекса";
        }
        return false;
    }
    out.push_back(0x45);
    out.push_back(static_cast<std::uint8_t>(rest));
    out.push_back(0x00);
    return true;
}

void setError(std::u16string* error, std::u16string text) {
    if (error != nullptr) {
        *error = std::move(text);
    }
}

} // namespace

std::uint32_t fieldKeyWidth(const Field& field) {
    switch (field.type) {
    case FieldType::Binary:
        return field.length;
    case FieldType::Boolean:
        return 1;
    case FieldType::Number:
        return (field.length + 2) / 2;
    case FieldType::FixedString:
        return field.length * 2;
    case FieldType::VariableString:
        return field.length * 3 + 2;
    case FieldType::Version:
        return 16;
    case FieldType::Version8:
        return 8;
    case FieldType::DateTime:
        return 7;
    default:
        return 0;
    }
}

bool encodeStringSortKey(std::u16string_view text, std::vector<std::uint8_t>& out,
                         std::u16string* error) {
    return encodeStringUnchecked(text.data(), text.size(), out, error);
}

bool encodeFieldKey(const Table& table, const Field& field, std::span<const std::uint8_t> raw,
                    std::vector<std::uint8_t>& out, std::u16string* error) {
    out.clear();
    const std::uint32_t width = fieldKeyWidth(field);
    if (field.nullable) {
        if (raw.empty()) {
            setError(error, u"Поле " + field.name + u" короче своего признака NULL");
            return false;
        }
        const std::uint8_t flag = raw[0];
        raw = raw.subspan(1);
        if (flag == 0) {
            if (field.type == FieldType::VariableString) {
                out.push_back(0x00);
                out.push_back(0x01);
                out.push_back(0x00);
                return true;
            }
            out.push_back(0x00);
            out.push_back(0x01);
            out.resize(1 + width, 0x00);
            return true;
        }
        out.push_back(0x01);
        std::vector<std::uint8_t> payload;
        std::u16string localError;
        Field valueField = field;
        valueField.nullable = false;
        if (!encodeFieldKey(table, valueField, raw, payload, &localError)) {
            setError(error, localError);
            return false;
        }
        out.insert(out.end(), payload.begin(), payload.end());
        if (field.type != FieldType::VariableString && out.size() != 1 + width) {
            setError(error, u"Поле " + field.name + u" дало ключ неверной длины");
            return false;
        }
        return true;
    }

    switch (field.type) {
    case FieldType::Binary:
    case FieldType::DateTime:
    case FieldType::Boolean:
    case FieldType::Version:
    case FieldType::Version8:
        if (raw.size() != width) {
            setError(error, u"Поле " + field.name + u" в записи имеет длину " +
                                ascii(std::to_string(raw.size())) + u", ожидалась " +
                                ascii(std::to_string(width)));
            return false;
        }
        out.assign(raw.begin(), raw.end());
        return true;
    case FieldType::Number: {
        if (raw.size() != width) {
            setError(error, u"Поле " + field.name + u" в записи имеет длину " +
                                ascii(std::to_string(raw.size())) + u", ожидалась " +
                                ascii(std::to_string(width)));
            return false;
        }
        out.assign(raw.begin(), raw.end());
        // Negative decimal numbers are complemented digit by digit so that the
        // byte order matches the numeric order.
        if ((out[0] & 0xF0) == 0) {
            bool carry = false;
            for (std::uint32_t i = field.length; i > 0; --i) {
                const std::size_t byte = i >> 1;
                std::uint8_t digit = 0;
                const bool low = (i & 1) != 0;
                if (low) {
                    digit = out[byte] & 0x0F;
                } else {
                    digit = (out[byte] >> 4) & 0x0F;
                }
                if (carry) {
                    digit = static_cast<std::uint8_t>(9 - digit);
                } else if (digit != 0) {
                    carry = true;
                    digit = static_cast<std::uint8_t>(10 - digit);
                }
                if (low) {
                    out[byte] = static_cast<std::uint8_t>((out[byte] & 0xF0) | digit);
                } else {
                    out[byte] = static_cast<std::uint8_t>((out[byte] & 0x0F) | (digit << 4));
                }
            }
            if (!carry) {
                out[0] = 0x10;
            }
        }
        return true;
    }
    case FieldType::VariableString: {
        if (raw.size() < 2) {
            setError(error, u"Поле " + field.name + u" короче двухбайтового счётчика");
            return false;
        }
        const std::uint32_t count = ByteReader::u16At(raw, 0);
        if (2 + count * 2 > raw.size()) {
            setError(error, u"Поле " + field.name + u" объявляет " +
                                ascii(std::to_string(count)) + u" символов, а в записи их нет");
            return false;
        }
        std::u16string text;
        text.resize(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            text[i] = static_cast<char16_t>(raw[2 + i * 2] | (raw[3 + i * 2] << 8));
        }
        return encodeStringUnchecked(text.data(), text.size(), out, error);
    }
    case FieldType::FixedString:
        setError(error, u"Индексируемые поля фиксированной строки (NC) пока не "
                        u"поддерживаются");
        return false;
    default:
        setError(error, u"Поле " + field.name + u" типа " + fieldTypeCode(field.type) +
                            u" не может входить в индекс");
        return false;
    }
}

bool encodeIndexKey(const Table& table, const std::vector<std::u16string>& fieldNames,
                    std::span<const std::uint8_t> record, std::uint32_t keyLength,
                    std::vector<std::uint8_t>& out, std::u16string* error) {
    out.clear();
    for (const std::u16string& name : fieldNames) {
        const Field* field = table.findField(name);
        if (field == nullptr) {
            setError(error, u"В таблице " + table.name() + u" нет поля " + name +
                                u", объявленного в индексе");
            return false;
        }
        const std::size_t end = static_cast<std::size_t>(field->offset) + field->size;
        if (end > record.size()) {
            setError(error, u"Поле " + name + u" выходит за границы записи");
            return false;
        }
        std::vector<std::uint8_t> part;
        if (!encodeFieldKey(table, *field, record.subspan(field->offset, field->size), part,
                            error)) {
            return false;
        }
        out.insert(out.end(), part.begin(), part.end());
        if (out.size() > keyLength) {
            setError(error, u"Ключ индекса переполнен на поле " + name + u" (нужно " +
                                ascii(std::to_string(out.size())) + u" байт из " +
                                ascii(std::to_string(keyLength)) + u")");
            return false;
        }
    }
    out.resize(keyLength, std::uint8_t{0});
    return true;
}

bool computeIndexKey(const Table& table, const std::vector<std::u16string>& fieldNames,
                     std::span<const std::uint8_t> record, std::uint32_t keyLength,
                     std::vector<std::uint8_t>& key, std::u16string* error) {
    return encodeIndexKey(table, fieldNames, record, keyLength, key, error);
}

} // namespace v8::storage
