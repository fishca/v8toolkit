#include "index_key.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

#include "v8/base/string_utils.h"
#include "v8/storage/bytes.h"
#include "v8/storage/database.h"

namespace v8::storage {
namespace {

/// Alphabet of a character inside a string sort key.  Each alphabet has its own
/// weight table and a class-switch byte sequence.
enum class Alphabet : std::uint8_t { Default, Cyrillic, CyrillicExtended };

/// One collation element of a character: an alphabet plus up to three weight
/// bytes (`\u2044` is the only measured code longer than two bytes).
struct Element {
    Alphabet alphabet = Alphabet::Default;
    std::uint8_t bytes[3]{};
    std::uint8_t length = 0;
};

/// Encoded form of one character: one or more primary elements and, for
/// accented letters, the secondary mark attached to one of those elements.
struct CharacterCode {
    Element elements[3];
    std::uint8_t count = 0;
    /// Index in `elements` the accent belongs to; 0xFF — no accent.
    std::uint8_t accentIndex = 0xFF;
    std::uint8_t accent[2]{};
    std::uint8_t accentLength = 0;
};

/// A letter encoded by one weight byte inside an alphabet.
struct SingleWeight {
    char16_t character;
    std::uint8_t weight;
};

/// A symbol encoded by 1-3 weight bytes of the default alphabet.
struct MultiWeight {
    char16_t character;
    std::uint8_t bytes[3];
    std::uint8_t length;
};

/// A character that expands into several primary elements (`…` is three dots,
/// `№` is "No", `™` is "TM").
struct Expansion {
    char16_t character;
    std::uint8_t count;
    std::uint8_t weights[3];
};

/// An accented letter: the primary weight of the base letter plus a secondary
/// mark.  `ё` shares the primary weight of `е` and differs only in the mark.
struct Accented {
    char16_t character;
    std::uint8_t weight;
    std::uint8_t accent[2];
    std::uint8_t accentLength;
};

/// Default alphabet: symbols and typography.  Digits and Latin letters are
/// computed from their position (see encodeCharacter); every other code below
/// was measured on real databases, one row per character.
constexpr MultiWeight kDefaultWeights[] = {
    {u'\u0020', {0x04}, 1},
    {u'\u0021', {0x08, 0x79}, 2},
    {u'\u0022', {0x0a, 0x9b}, 2},
    {u'\u0023', {0x0b, 0x6f}, 2},
    {u'\u0024', {0x0f, 0x0e}, 2},
    {u'\u0025', {0x0b, 0x71}, 2},
    {u'\u0026', {0x0b, 0x6b}, 2},
    {u'\u0027', {0x0a, 0x8d}, 2},
    {u'\u0028', {0x0a, 0xaf}, 2},
    {u'\u0029', {0x0a, 0xb1}, 2},
    {u'\u002A', {0x0b, 0x5d}, 2},
    {u'\u002B', {0x0d, 0x69}, 2},
    {u'\u002C', {0x07}, 1},
    {u'\u002D', {0x06, 0x10}, 2},
    {u'\u002E', {0x09}, 1},
    {u'\u002F', {0x0b, 0x67}, 2},
    {u'\u003A', {0x08, 0x5b}, 2},
    {u'\u003B', {0x08, 0x54}, 2},
    {u'\u003C', {0x0d, 0x71}, 2},
    {u'\u003D', {0x0d, 0x73}, 2},
    {u'\u003E', {0x0d, 0x75}, 2},
    {u'\u003F', {0x08, 0x80}, 2},
    {u'\u0040', {0x0b, 0x5b}, 2},
    {u'\u005B', {0x0a, 0xb3}, 2},
    {u'\u005C', {0x0b, 0x69}, 2},
    {u'\u005D', {0x0a, 0xb5}, 2},
    {u'\u005E', {0x0d, 0x0f}, 2},
    {u'\u005F', {0x06, 0x0c}, 2},
    {u'\u0060', {0x0d, 0x0a}, 2},
    {u'\u007B', {0x0a, 0xb7}, 2},
    {u'\u007C', {0x0d, 0x79}, 2},
    {u'\u007D', {0x0a, 0xb9}, 2},
    {u'\u007E', {0x0d, 0x7d}, 2},
    {u'\u00AB', {0x0a, 0xab}, 2},
    {u'\u00BB', {0x0a, 0xad}, 2},
    {u'\u201E', {0x0a, 0xa1}, 2},
    {u'\u201C', {0x0a, 0x9d}, 2},
    {u'\u201D', {0x0a, 0x9f}, 2},
    {u'\u2018', {0x0a, 0x8f}, 2},
    {u'\u2019', {0x0a, 0x91}, 2},
    {u'\u2014', {0x06, 0x1b}, 2},
    {u'\u2013', {0x06, 0x19}, 2},
    {u'\u2022', {0x0b, 0x81}, 2},
    {u'\u00B7', {0x0a, 0x4e}, 2},
    {u'\u00B0', {0x0d, 0x5a}, 2},
    {u'\u00B1', {0x0d, 0x6b}, 2},
    {u'\u00D7', {0x0d, 0x6f}, 2},
    {u'\u00F7', {0x0d, 0x6d}, 2},
    {u'\u20AC', {0x0f, 0x3c}, 2},
    {u'\u00A7', {0x0d, 0x1a}, 2},
    {u'\u00A9', {0x0d, 0x1e}, 2},
    {u'\u00AE', {0x0d, 0x20}, 2},
    {u'\u2044', {0x0d, 0x22, 0x04}, 3},
    {u'\u00A6', {0x0d, 0x7b}, 2},
    {u'\u00A4', {0x0f, 0x0a}, 2},
    {u'\u00A0', {0x04}, 1},
};

/// Cyrillic letters of the basic alphabet, one byte each.
constexpr SingleWeight kCyrillicWeights[] = {
    {u'\u0410', 0x0a},
    {u'\u0411', 0x16},
    {u'\u0412', 0x18},
    {u'\u0413', 0x1a},
    {u'\u0414', 0x24},
    {u'\u0415', 0x34},
    {u'\u0416', 0x3a},
    {u'\u0417', 0x42},
    {u'\u0418', 0x5a},
    {u'\u0419', 0x66},
    {u'\u041A', 0x6c},
    {u'\u041B', 0x7c},
    {u'\u041C', 0x8e},
    {u'\u041D', 0x94},
    {u'\u041E', 0xa4},
    {u'\u041F', 0xac},
    {u'\u0420', 0xb4},
    {u'\u0421', 0xba},
    {u'\u0422', 0xc0},
    {u'\u0423', 0xce},
    {u'\u0424', 0xde},
    {u'\u0425', 0xe0},
    {u'\u0426', 0xf8},
    {u'\u0430', 0x0a},
    {u'\u0431', 0x16},
    {u'\u0432', 0x18},
    {u'\u0433', 0x1a},
    {u'\u0434', 0x24},
    {u'\u0435', 0x34},
    {u'\u0436', 0x3a},
    {u'\u0437', 0x42},
    {u'\u0438', 0x5a},
    {u'\u0439', 0x66},
    {u'\u043A', 0x6c},
    {u'\u043B', 0x7c},
    {u'\u043C', 0x8e},
    {u'\u043D', 0x94},
    {u'\u043E', 0xa4},
    {u'\u043F', 0xac},
    {u'\u0440', 0xb4},
    {u'\u0441', 0xba},
    {u'\u0442', 0xc0},
    {u'\u0443', 0xce},
    {u'\u0444', 0xde},
    {u'\u0445', 0xe0},
    {u'\u0446', 0xf8},
    {u'\u0406', 0x60},
    {u'\u0456', 0x60},
    {u'\u0404', 0x38},
    {u'\u0454', 0x38},
    {u'\u04D8', 0x10},
    {u'\u04D9', 0x10},
    {u'\u0492', 0x1c},
    {u'\u0493', 0x1c},
    {u'\u049A', 0x6e},
    {u'\u049B', 0x6e},
    {u'\u04A2', 0x98},
    {u'\u04A3', 0x98},
    {u'\u04E8', 0xa8},
    {u'\u04E9', 0xa8},
    {u'\u04B0', 0xd8},
    {u'\u04B1', 0xd8},
    {u'\u04AE', 0xd6},
    {u'\u04AF', 0xd6},
    {u'\u04BA', 0xe8},
    {u'\u04BB', 0xe8},
};

/// Cyrillic letters of the extended alphabet (ч ш щ ъ ы ь э ю я).
constexpr SingleWeight kExtendedWeights[] = {
    {u'\u0427', 0x0b},
    {u'\u0428', 0x1f},
    {u'\u0429', 0x23},
    {u'\u042A', 0x2b},
    {u'\u042B', 0x2f},
    {u'\u042C', 0x33},
    {u'\u042D', 0x3b},
    {u'\u042E', 0x3f},
    {u'\u042F', 0x45},
    {u'\u0447', 0x0b},
    {u'\u0448', 0x1f},
    {u'\u0449', 0x23},
    {u'\u044A', 0x2b},
    {u'\u044B', 0x2f},
    {u'\u044C', 0x33},
    {u'\u044D', 0x3b},
    {u'\u044E', 0x3f},
    {u'\u044F', 0x45},
};

/// Characters that expand into several primary elements.
constexpr Expansion kExpansions[] = {
    {u'\u2116', 2, {0x41, 0x43}},
    {u'\u2026', 3, {0x09, 0x09, 0x09}},
    {u'\u2122', 2, {0x4d, 0x3f}},
};

/// Accented letters whose secondary mark was measured.
constexpr Accented kAccented[] = {
    {u'\u0401', 0x34, {0x9d}, 1},
    {u'\u0451', 0x34, {0x9d}, 1},
    {u'\u0407', 0x60, {0x9d}, 1},
    {u'\u0457', 0x60, {0x9d}, 1},
    {u'\u0490', 0x1a, {0xe0, 0xad}, 2},
    {u'\u0491', 0x1a, {0xe0, 0xad}, 2},
    {u'\u040E', 0xce, {0x91}, 1},
    {u'\u045E', 0xce, {0x91}, 1},
};

/// Case folding for comparison: letters compare without regard to case.
char16_t foldCase(char16_t ch) {
    if (ch >= u'А' && ch <= u'Я') {
        return static_cast<char16_t>(ch + (u'а' - u'А'));
    }
    if (ch >= u'A' && ch <= u'Z') {
        return static_cast<char16_t>(ch + (u'a' - u'A'));
    }
    switch (ch) {
    case u'Ё':
        return u'ё';
    case 0x0406: // І
        return 0x0456;
    case 0x0407: // Ї
        return 0x0457;
    case 0x0404: // Є
        return 0x0454;
    case 0x040E: // Ў
        return 0x045E;
    case 0x0490: // Ґ
        return 0x0491;
    case 0x04D8: // Ә
        return 0x04D9;
    case 0x0492: // Ғ
        return 0x0493;
    case 0x049A: // Қ
        return 0x049B;
    case 0x04A2: // Ң
        return 0x04A3;
    case 0x04E8: // Ө
        return 0x04E9;
    case 0x04B0: // Ұ
        return 0x04B1;
    case 0x04AE: // Ү
        return 0x04AF;
    case 0x04BA: // Һ
        return 0x04BB;
    default:
        return ch;
    }
}

/// Returns false when the character has no verified code yet: writing an index
/// key with a guessed weight would corrupt the tree, so the caller must refuse.
bool encodeCharacter(char16_t ch, CharacterCode& code) {
    code = CharacterCode{};
    const char16_t folded = foldCase(ch);
    if (folded >= u'0' && folded <= u'9') {
        code.elements[0] = Element{
            Alphabet::Default,
            {static_cast<std::uint8_t>(0x12 + 2 * (folded - u'0')), 0, 0}, 1};
        code.count = 1;
        return true;
    }
    if (folded >= u'a' && folded <= u'z') {
        code.elements[0] = Element{
            Alphabet::Default,
            {static_cast<std::uint8_t>(0x27 + 2 * (folded - u'a')), 0, 0}, 1};
        code.count = 1;
        return true;
    }
    if (ch == u'\u00AD') {
        // A soft hyphen never takes part in comparison: it yields no element.
        return true;
    }
    for (const Expansion& entry : kExpansions) {
        if (entry.character == ch) {
            code.count = entry.count;
            for (std::uint8_t i = 0; i < entry.count; ++i) {
                code.elements[i] = Element{Alphabet::Default, {entry.weights[i], 0, 0}, 1};
            }
            return true;
        }
    }
    for (const MultiWeight& entry : kDefaultWeights) {
        if (entry.character == ch) {
            code.elements[0].alphabet = Alphabet::Default;
            code.elements[0].length = entry.length;
            for (std::uint8_t i = 0; i < entry.length; ++i) {
                code.elements[0].bytes[i] = entry.bytes[i];
            }
            code.count = 1;
            return true;
        }
    }
    for (const Accented& entry : kAccented) {
        if (entry.character == folded || entry.character == ch) {
            code.elements[0] = Element{Alphabet::Cyrillic, {entry.weight, 0, 0}, 1};
            code.count = 1;
            code.accentIndex = 0;
            code.accentLength = entry.accentLength;
            for (std::uint8_t i = 0; i < entry.accentLength; ++i) {
                code.accent[i] = entry.accent[i];
            }
            return true;
        }
    }
    for (const SingleWeight& entry : kCyrillicWeights) {
        if (entry.character == folded || entry.character == ch) {
            code.elements[0] = Element{Alphabet::Cyrillic, {entry.weight, 0, 0}, 1};
            code.count = 1;
            return true;
        }
    }
    for (const SingleWeight& entry : kExtendedWeights) {
        if (entry.character == folded || entry.character == ch) {
            code.elements[0] = Element{Alphabet::CyrillicExtended, {entry.weight, 0, 0}, 1};
            code.count = 1;
            return true;
        }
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

/// Length of the primary level (or of the tail that follows the last accent).
/// Values up to 68 are stored in one byte; larger ones repeat the `0x45` byte
/// once per 64 characters and store the rest in the last byte.
void appendTerminatorLength(std::uint32_t value, std::vector<std::uint8_t>& out) {
    while (value > 0x44) {
        out.push_back(0x45);
        value -= 0x40;
    }
    out.push_back(static_cast<std::uint8_t>(value));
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

    // Primary elements and the secondary marks attached to them.
    std::vector<Element> elements;
    elements.reserve(length);
    struct Mark {
        std::size_t element;
        std::uint8_t bytes[2];
        std::uint8_t length;
    };
    std::vector<Mark> marks;
    for (std::size_t i = 0; i < length; ++i) {
        CharacterCode code;
        if (!encodeCharacter(text[i], code)) {
            if (error != nullptr) {
                *error = u"Нет проверенного кода сортировки для символа " +
                         characterName(text[i]) +
                         u": такая строка не может быть записана в индексируемое поле";
            }
            return false;
        }
        const std::size_t base = elements.size();
        for (std::uint8_t e = 0; e < code.count; ++e) {
            elements.push_back(code.elements[e]);
        }
        if (code.accentLength != 0) {
            Mark mark{base + code.accentIndex, {code.accent[0], code.accent[1]},
                      code.accentLength};
            marks.push_back(mark);
        }
    }

    out.reserve(elements.size() + marks.size() * 2 + 8);
    bool first = true;
    Alphabet current = Alphabet::Default;
    for (const Element& element : elements) {
        if (first) {
            if (element.alphabet == Alphabet::Cyrillic) {
                out.push_back(0x5C);
            } else if (element.alphabet == Alphabet::CyrillicExtended) {
                out.push_back(0x5D);
            }
            first = false;
        } else if (element.alphabet != current) {
            appendClassSwitch(current, element.alphabet, out);
        }
        current = element.alphabet;
        for (std::uint8_t b = 0; b < element.length; ++b) {
            out.push_back(element.bytes[b]);
        }
    }
    // Separator of the primary level.
    out.push_back(0x01);
    if (elements.empty()) {
        out.push_back(0x00);
        return true;
    }

    // Secondary level: for every accented element, the number of elements since
    // the previous accent (`0x46` per 64) and the mark itself.  Accents go in
    // element order, so adjacent marks encode a zero distance.
    std::size_t remaining = elements.size();
    if (!marks.empty()) {
        std::size_t next = 0;
        for (const Mark& mark : marks) {
            std::size_t skip = mark.element - next;
            while (skip >= 64) {
                out.push_back(0x46);
                skip -= 64;
            }
            out.push_back(static_cast<std::uint8_t>(0x86 - skip));
            for (std::uint8_t b = 0; b < mark.length; ++b) {
                out.push_back(mark.bytes[b]);
            }
            next = mark.element + 1;
        }
        remaining = elements.size() - next;
    }
    // The tail ends with the number of elements left after the last accent.  A
    // string that ends with an accented element has nothing to add.
    if (remaining > 0) {
        appendTerminatorLength(static_cast<std::uint32_t>(remaining) + 4, out);
    }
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
        if (!encodeStringUnchecked(text.data(), text.size(), out, error)) {
            return false;
        }
        // The format gives the sort key of a string exactly `3 * length + 2`
        // bytes.  The platform fills that buffer and drops the rest, which for
        // strings made almost entirely of accented letters can cut the closing
        // byte; the measured files show 767 bytes for a 255-letter value.
        if (out.size() > width) {
            out.resize(width);
        }
        return true;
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
