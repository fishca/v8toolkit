#include "v8/metadata/cf_text.h"

#include <algorithm>
#include <limits>

namespace v8::metadata::cf {
namespace {

bool isSpaceChar(char16_t ch) {
    switch (ch) {
    case u' ':
    case u'\t':
    case u'\r':
    case u'\n':
    case u'\v':
    case u'\f':
    case 0x00A0:
        return true;
    default:
        return false;
    }
}

std::u16string_view trimView(std::u16string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && isSpaceChar(text[begin])) {
        ++begin;
    }
    while (end > begin && isSpaceChar(text[end - 1])) {
        --end;
    }
    return text.substr(begin, end - begin);
}

bool isHexDigit(char16_t ch) {
    return (ch >= u'0' && ch <= u'9') || (ch >= u'a' && ch <= u'f') || (ch >= u'A' && ch <= u'F');
}

char16_t toLowerHex(char16_t ch) {
    return (ch >= u'A' && ch <= u'F') ? static_cast<char16_t>(ch - u'A' + u'a') : ch;
}

std::u16string u16Number(std::size_t value) {
    std::u16string text;
    do {
        text.insert(text.begin(), static_cast<char16_t>(u'0' + value % 10));
        value /= 10;
    } while (value != 0);
    return text;
}

class Parser {
public:
    Parser(std::u16string_view text, TextError* error) : text_(text), error_(error) {}

    bool parse(TextNode& root) {
        skipWhitespace();
        if (atEnd()) {
            fail(u"Пустой текст");
            return false;
        }
        if (!parseValue(root)) {
            return false;
        }
        skipWhitespace();
        if (!atEnd()) {
            fail(u"Лишние данные после значения");
            return false;
        }
        return true;
    }

    bool parseSequence(TextNode& root) {
        skipWhitespace();
        if (atEnd()) {
            fail(u"Пустой текст");
            return false;
        }

        TextNode first;
        if (!parseValue(first)) {
            return false;
        }
        skipWhitespace();
        if (atEnd()) {
            root = std::move(first);
            return true;
        }

        TextNode sequence;
        sequence.kind = TextNode::Kind::List;
        sequence.children.push_back(std::move(first));

        for (;;) {
            if (current() != u',') {
                fail(u"Ожидалась запятая между значениями");
                return false;
            }
            advance();
            skipWhitespace();
            if (atEnd()) {
                fail(u"Неожиданный конец текста после запятой");
                return false;
            }

            TextNode value;
            if (!parseValue(value)) {
                return false;
            }
            sequence.children.push_back(std::move(value));

            skipWhitespace();
            if (atEnd()) {
                root = std::move(sequence);
                return true;
            }
        }
    }

private:
    bool atEnd() const {
        return position_ >= text_.size();
    }

    char16_t current() const {
        return atEnd() ? char16_t{} : text_[position_];
    }

    void advance() {
        if (atEnd()) {
            return;
        }
        if (text_[position_] == u'\n') {
            ++line_;
            column_ = 1;
        } else {
            ++column_;
        }
        ++position_;
    }

    void skipWhitespace() {
        while (!atEnd() && isSpaceChar(current())) {
            advance();
        }
    }

    void fail(std::u16string_view message) {
        if (error_ == nullptr) {
            return;
        }
        error_->line = line_;
        error_->column = column_;
        error_->message = message;
    }

    bool parseValue(TextNode& node) {
        skipWhitespace();
        if (atEnd()) {
            fail(u"Неожиданный конец текста");
            return false;
        }

        if (current() == u'{') {
            return parseList(node);
        }
        if (current() == u'"') {
            return parseString(node);
        }
        return parsePlainValue(node);
    }

    bool parseList(TextNode& node) {
        node.kind = TextNode::Kind::List;
        advance(); // '{'

        skipWhitespace();
        if (atEnd()) {
            fail(u"Не закрыта фигурная скобка");
            return false;
        }
        if (current() == u'}') {
            advance();
            return true;
        }

        bool afterComma = false;
        for (;;) {
            skipWhitespace();
            if (atEnd()) {
                fail(u"Не закрыта фигурная скобка");
                return false;
            }

            if (current() == u'}') {
                if (afterComma) {
                    node.children.emplace_back();
                }
                advance();
                return true;
            }

            if (current() == u',') {
                node.children.emplace_back();
                afterComma = true;
                advance();
                continue;
            }

            TextNode child;
            if (!parseValue(child)) {
                return false;
            }
            node.children.push_back(std::move(child));
            afterComma = false;

            skipWhitespace();
            if (atEnd()) {
                fail(u"Не закрыта фигурная скобка");
                return false;
            }
            if (current() == u',') {
                afterComma = true;
                advance();
                continue;
            }
            if (current() == u'}') {
                advance();
                return true;
            }

            fail(u"Ожидалась запятая или закрывающая скобка");
            return false;
        }
    }

    bool parseString(TextNode& node) {
        node.kind = TextNode::Kind::String;
        advance(); // opening quote

        while (!atEnd()) {
            const char16_t ch = current();
            if (ch == u'"') {
                advance();
                if (!atEnd() && current() == u'"') {
                    node.value.push_back(u'"');
                    advance();
                    continue;
                }
                return true;
            }
            node.value.push_back(ch);
            advance();
        }

        fail(u"Не закрыта кавычка");
        return false;
    }

    bool parsePlainValue(TextNode& node) {
        node.kind = TextNode::Kind::Value;
        const std::size_t start = position_;
        while (!atEnd()) {
            const char16_t ch = current();
            if (ch == u',' || ch == u'}') {
                break;
            }
            advance();
        }
        node.value = std::u16string(trimView(text_.substr(start, position_ - start)));
        return true;
    }

    std::u16string_view text_;
    TextError* error_ = nullptr;
    std::size_t position_ = 0;
    std::size_t line_ = 1;
    std::size_t column_ = 1;
};

bool hasUtf16LeBom(std::span<const std::uint8_t> data) {
    return data.size() >= 2 && data[0] == 0xFF && data[1] == 0xFE;
}

bool hasUtf16BeBom(std::span<const std::uint8_t> data) {
    return data.size() >= 2 && data[0] == 0xFE && data[1] == 0xFF;
}

bool hasUtf8Bom(std::span<const std::uint8_t> data) {
    return data.size() >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF;
}

std::u16string decodeUtf16(std::span<const std::uint8_t> data, bool littleEndian) {
    std::u16string text;
    text.reserve((data.size() - 2) / 2);
    for (std::size_t offset = 2; offset + 1 < data.size(); offset += 2) {
        const char16_t codeUnit =
            littleEndian ? static_cast<char16_t>(data[offset] | (data[offset + 1] << 8))
                         : static_cast<char16_t>((data[offset] << 8) | data[offset + 1]);
        text.push_back(codeUnit);
    }
    if (!text.empty() && text.front() == 0xFEFF) {
        text.erase(text.begin());
    }
    return text;
}

bool looksLikeUtf16(std::span<const std::uint8_t> data, bool* littleEndian) {
    const std::size_t sampleSize = std::min<std::size_t>(data.size(), 512);
    if (sampleSize < 4) {
        return false;
    }

    std::size_t zeroEven = 0;
    std::size_t zeroOdd = 0;
    std::size_t asciiEven = 0;
    std::size_t asciiOdd = 0;
    for (std::size_t i = 0; i < sampleSize; ++i) {
        const std::uint8_t byte = data[i];
        const bool zero = byte == 0;
        const bool ascii = byte >= 0x09 && byte < 0x7F;
        if ((i & 1U) == 0) {
            zeroEven += zero ? 1 : 0;
            asciiEven += ascii ? 1 : 0;
        } else {
            zeroOdd += zero ? 1 : 0;
            asciiOdd += ascii ? 1 : 0;
        }
    }

    const std::size_t evenCount = (sampleSize + 1) / 2;
    const std::size_t oddCount = sampleSize / 2;

    // UTF-16LE ASCII text has non-zero bytes at even positions and zeroes at
    // odd positions; UTF-16BE is the opposite.
    if (zeroOdd * 10 > oddCount * 7 && asciiEven * 10 > evenCount * 3) {
        *littleEndian = true;
        return true;
    }
    if (zeroEven * 10 > evenCount * 7 && asciiOdd * 10 > oddCount * 3) {
        *littleEndian = false;
        return true;
    }
    return false;
}

bool decodeUtf8(std::span<const std::uint8_t> data, std::u16string& text) {
    text.clear();
    text.reserve(data.size());

    std::size_t i = 0;
    while (i < data.size()) {
        const std::uint8_t first = data[i];
        if (first < 0x80) {
            text.push_back(first);
            ++i;
            continue;
        }

        std::size_t length = 0;
        std::uint32_t codePoint = 0;
        if (first >= 0xC2 && first <= 0xDF) {
            length = 2;
            codePoint = first & 0x1FU;
        } else if (first >= 0xE0 && first <= 0xEF) {
            length = 3;
            codePoint = first & 0x0FU;
        } else if (first >= 0xF0 && first <= 0xF4) {
            length = 4;
            codePoint = first & 0x07U;
        } else {
            return false;
        }

        if (i + length > data.size()) {
            return false;
        }
        for (std::size_t k = 1; k < length; ++k) {
            const std::uint8_t continuation = data[i + k];
            if ((continuation & 0xC0U) != 0x80U) {
                return false;
            }
            codePoint = (codePoint << 6) | (continuation & 0x3FU);
        }

        if ((length == 3 && codePoint < 0x800) || (length == 4 && codePoint < 0x10000) ||
            codePoint > 0x10FFFF || (codePoint >= 0xD800 && codePoint <= 0xDFFF)) {
            return false;
        }

        if (codePoint < 0x10000) {
            text.push_back(static_cast<char16_t>(codePoint));
        } else {
            const std::uint32_t scalar = codePoint - 0x10000;
            text.push_back(static_cast<char16_t>(0xD800 + (scalar >> 10)));
            text.push_back(static_cast<char16_t>(0xDC00 + (scalar & 0x3FF)));
        }
        i += length;
    }
    return true;
}

// Windows-1251 bytes 0x80-0xFF.  1C 8.0 wrote some descriptors without a BOM
// in the system encoding; the table keeps the reader independent of the host
// locale (Qt's QStringConverter has no cp1251 on all platforms either).
const char16_t kCp1251High[128] = {
    0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021, 0x20AC, 0x2030, 0x0409, 0x2039,
    0x040A, 0x040C, 0x040B, 0x040F, 0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x0098, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F, 0x00A0, 0x040E, 0x045E, 0x0408,
    0x00A4, 0x0490, 0x00A6, 0x00A7, 0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407,
    0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7, 0x0451, 0x2116, 0x0454, 0x00BB,
    0x0458, 0x0405, 0x0455, 0x0457, 0x0410, 0x0411, 0x0412, 0x0413, 0x0414, 0x0415, 0x0416, 0x0417,
    0x0418, 0x0419, 0x041A, 0x041B, 0x041C, 0x041D, 0x041E, 0x041F, 0x0420, 0x0421, 0x0422, 0x0423,
    0x0424, 0x0425, 0x0426, 0x0427, 0x0428, 0x0429, 0x042A, 0x042B, 0x042C, 0x042D, 0x042E, 0x042F,
    0x0430, 0x0431, 0x0432, 0x0433, 0x0434, 0x0435, 0x0436, 0x0437, 0x0438, 0x0439, 0x043A, 0x043B,
    0x043C, 0x043D, 0x043E, 0x043F, 0x0440, 0x0441, 0x0442, 0x0443, 0x0444, 0x0445, 0x0446, 0x0447,
    0x0448, 0x0449, 0x044A, 0x044B, 0x044C, 0x044D, 0x044E, 0x044F};

std::u16string decodeCp1251(std::span<const std::uint8_t> data) {
    std::u16string text;
    text.reserve(data.size());
    for (const std::uint8_t byte : data) {
        text.push_back(byte < 0x80 ? static_cast<char16_t>(byte) : kCp1251High[byte - 0x80]);
    }
    return text;
}

// Single-byte text contains no NUL and no control characters outside \t\r\n:
// such bytes appear in binary data, where cp1251 would only produce garbage.
bool looksLikeSingleByteText(std::span<const std::uint8_t> data) {
    const std::size_t sampleSize = std::min<std::size_t>(data.size(), 512);
    for (std::size_t i = 0; i < sampleSize; ++i) {
        const std::uint8_t byte = data[i];
        if (byte == 0) {
            return false;
        }
        if (byte < 0x09 || (byte > 0x0D && byte < 0x20)) {
            return false;
        }
    }
    return true;
}

} // namespace

std::u16string TextError::toString() const {
    if (line == 0) {
        return message;
    }
    return u"Строка " + u16Number(line) + u", позиция " + u16Number(column) + u": " + message;
}

bool TextNode::isInteger() const {
    if (kind == Kind::List) {
        return false;
    }
    bool ok = false;
    toInteger(&ok);
    return ok;
}

bool TextNode::isGuid() const {
    return kind != Kind::List && isGuidText(value);
}

std::int64_t TextNode::toInteger(bool* ok) const {
    if (ok != nullptr) {
        *ok = false;
    }
    if (kind == Kind::List) {
        return 0;
    }

    const std::u16string_view trimmed = trimView(value);
    if (trimmed.empty()) {
        return 0;
    }

    std::size_t position = 0;
    bool negative = false;
    if (trimmed[position] == u'-') {
        negative = true;
        ++position;
    }
    if (position >= trimmed.size()) {
        return 0;
    }

    std::int64_t result = 0;
    for (; position < trimmed.size(); ++position) {
        const char16_t ch = trimmed[position];
        if (ch < u'0' || ch > u'9') {
            return 0;
        }
        if (result > (std::numeric_limits<std::int64_t>::max() - (ch - u'0')) / 10) {
            return 0;
        }
        result = result * 10 + (ch - u'0');
    }

    if (ok != nullptr) {
        *ok = true;
    }
    return negative ? -result : result;
}

std::u16string TextNode::normalizedGuid() const {
    return kind == Kind::List ? std::u16string() : normalizeGuidText(value);
}

const TextNode* TextNode::child(std::size_t index) const {
    return index < children.size() ? &children[index] : nullptr;
}

TextNode* TextNode::child(std::size_t index) {
    return index < children.size() ? &children[index] : nullptr;
}

bool parseText(std::u16string_view text, TextNode& root, TextError* error) {
    if (error != nullptr) {
        *error = TextError();
    }
    root = TextNode();
    Parser parser(text, error);
    return parser.parse(root);
}

bool parseSequence(std::u16string_view text, TextNode& root, TextError* error) {
    if (error != nullptr) {
        *error = TextError();
    }
    root = TextNode();
    Parser parser(text, error);
    return parser.parseSequence(root);
}

std::optional<std::u16string> decodeText(std::span<const std::uint8_t> data,
                                         std::u16string* encoding) {
    if (encoding != nullptr) {
        encoding->clear();
    }
    if (data.empty()) {
        return std::u16string();
    }

    if (hasUtf8Bom(data)) {
        std::u16string text;
        if (!decodeUtf8(data.subspan(3), text)) {
            return std::nullopt;
        }
        if (encoding != nullptr) {
            *encoding = u"UTF-8 (BOM)";
        }
        return text;
    }
    if (hasUtf16LeBom(data)) {
        if (encoding != nullptr) {
            *encoding = u"UTF-16LE (BOM)";
        }
        return decodeUtf16(data, true);
    }
    if (hasUtf16BeBom(data)) {
        if (encoding != nullptr) {
            *encoding = u"UTF-16BE (BOM)";
        }
        return decodeUtf16(data, false);
    }

    bool littleEndian = true;
    if (looksLikeUtf16(data, &littleEndian)) {
        if (encoding != nullptr) {
            *encoding = littleEndian ? u"UTF-16LE" : u"UTF-16BE";
        }
        return decodeUtf16(data, littleEndian);
    }

    std::u16string text;
    if (decodeUtf8(data, text)) {
        if (!text.empty() && text.front() == 0xFEFF) {
            text.erase(text.begin());
        }
        if (encoding != nullptr) {
            *encoding = u"UTF-8";
        }
        return text;
    }

    if (looksLikeSingleByteText(data)) {
        if (encoding != nullptr) {
            *encoding = u"Windows-1251";
        }
        return decodeCp1251(data);
    }

    return std::nullopt;
}

bool isGuidText(std::u16string_view text) {
    const std::u16string_view trimmed = trimView(text);
    if (trimmed.size() != 36) {
        return false;
    }
    for (std::size_t i = 0; i < trimmed.size(); ++i) {
        const char16_t ch = trimmed[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (ch != u'-') {
                return false;
            }
            continue;
        }
        if (!isHexDigit(ch)) {
            return false;
        }
    }
    return true;
}

std::u16string normalizeGuidText(std::u16string_view text) {
    const std::u16string_view trimmed = trimView(text);
    if (!isGuidText(trimmed)) {
        return std::u16string();
    }
    std::u16string result(trimmed);
    for (char16_t& ch : result) {
        ch = toLowerHex(ch);
    }
    return result;
}

namespace {

bool writesOnOneLine(const TextNode& node, const TextWriteOptions& options) {
    return !node.isList() || options.multilineFrom == 0 ||
           node.children.size() < options.multilineFrom;
}

void writeIndent(std::size_t depth, const TextWriteOptions& options, std::u16string& out) {
    out.append(depth * options.indentWidth, u' ');
}

// Appends the text of `node`.  `depth` is the nesting level of the node itself,
// used only when a list is written one child per line.
void writeNode(const TextNode& node, const TextWriteOptions& options, std::size_t depth,
               std::u16string& out) {
    switch (node.kind) {
    case TextNode::Kind::String: {
        out.push_back(u'"');
        for (const char16_t ch : node.value) {
            if (ch == u'"') {
                out.push_back(u'"');
            }
            out.push_back(ch);
        }
        out.push_back(u'"');
        return;
    }
    case TextNode::Kind::Value:
        out.append(node.value);
        return;
    case TextNode::Kind::List:
        break;
    }

    out.push_back(u'{');
    if (writesOnOneLine(node, options)) {
        for (std::size_t i = 0; i < node.children.size(); ++i) {
            if (i != 0) {
                out.push_back(u',');
            }
            writeNode(node.children[i], options, depth, out);
        }
        out.push_back(u'}');
        return;
    }

    // Several children, one per line: the parser skips blanks between values,
    // so the layout is only a matter of readability.
    for (std::size_t i = 0; i < node.children.size(); ++i) {
        if (i != 0) {
            out.push_back(u',');
        }
        out.push_back(u'\n');
        writeIndent(depth + 1, options, out);
        writeNode(node.children[i], options, depth + 1, out);
    }
    out.push_back(u'\n');
    writeIndent(depth, options, out);
    out.push_back(u'}');
}

} // namespace

std::u16string serializeText(const TextNode& root, const TextWriteOptions& options) {
    std::u16string out;
    writeNode(root, options, 0, out);
    return out;
}

namespace {

// Layout of 1C itself: a nested list starts on a new line, the new line has no
// indentation, and if the last child is a list the closing brace also moves to
// a new line.  Scalars stay on the line where they started:
//   {2,1,\r\n{4,0,\r\n{0},1,1,0,<guid>,0},0,1,\r\n{4,...},0}
void writeNode1C(const TextNode& node, std::u16string& out) {
    switch (node.kind) {
    case TextNode::Kind::String: {
        out.push_back(u'"');
        for (const char16_t ch : node.value) {
            if (ch == u'"') {
                out.push_back(u'"');
            }
            out.push_back(ch);
        }
        out.push_back(u'"');
        return;
    }
    case TextNode::Kind::Value:
        out.append(node.value);
        return;
    case TextNode::Kind::List:
        break;
    }

    out.push_back(u'{');
    for (std::size_t i = 0; i < node.children.size(); ++i) {
        if (i != 0) {
            out.push_back(u',');
        }
        const TextNode& child = node.children[i];
        if (child.isList()) {
            out.append(u"\r\n");
        }
        writeNode1C(child, out);
    }
    if (!node.children.empty() && node.children.back().isList()) {
        out.append(u"\r\n");
    }
    out.push_back(u'}');
}

} // namespace

std::u16string serializeText1C(const TextNode& root) {
    std::u16string out;
    writeNode1C(root, out);
    return out;
}

} // namespace v8::metadata::cf
