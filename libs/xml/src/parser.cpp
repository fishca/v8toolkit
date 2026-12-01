#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "v8/base/diagnostic.h"
#include "v8/xml/document.h"

namespace v8::xml {
namespace {

bool isNameStart(char16_t ch) {
    if ((ch >= u'a' && ch <= u'z') || (ch >= u'A' && ch <= u'Z') || ch == u'_') {
        return true;
    }
    return ch >= 0x80;
}

bool isNameChar(char16_t ch) {
    if (isNameStart(ch) || (ch >= u'0' && ch <= u'9') || ch == u'-' || ch == u'.' || ch == u':') {
        return true;
    }
    return false;
}

bool isWhitespace(char16_t ch) {
    return ch == u' ' || ch == u'\t' || ch == u'\r' || ch == u'\n';
}

int digitValue(char16_t ch) {
    if (ch >= u'0' && ch <= u'9') {
        return ch - u'0';
    }
    if (ch >= u'a' && ch <= u'f') {
        return ch - u'a' + 10;
    }
    if (ch >= u'A' && ch <= u'F') {
        return ch - u'A' + 10;
    }
    return -1;
}

void appendUtf8(std::u16string& out, std::uint32_t code) {
    if (code <= 0xFFFF) {
        out += static_cast<char16_t>(code);
        return;
    }
    if (code > 0x10FFFF) {
        out += static_cast<char16_t>(0xFFFD);
        return;
    }
    code -= 0x10000;
    out += static_cast<char16_t>(0xD800 + (code >> 10));
    out += static_cast<char16_t>(0xDC00 + (code & 0x3FF));
}

} // namespace

/// Recursive-descent XML reader.  It never throws: every problem is a
/// diagnostic with a source position, and a broken structure makes the whole
/// parse fail instead of producing a half-broken tree.
class detailParser {
public:
    detailParser(std::u16string_view text, base::DiagnosticSink* sink)
        : text_(text), sink_(sink) {}

    std::optional<XmlDocument> run() {
        auto root = std::make_unique<Node>(NodeKind::Document);

        if (!text_.empty() && text_[0] == u'\uFEFF') {
            bom_ = true;
            advance();
        }

        bool sawRoot = false;
        while (!atEnd()) {
            if (startsWith(u"<?")) {
                root->appendChild(parseProcessingInstruction());
            } else if (startsWith(u"<!--")) {
                root->appendChild(parseComment());
            } else if (startsWith(u"<!DOCTYPE")) {
                root->appendChild(parseDoctype());
            } else if (startsWith(u"<!")) {
                error(u"неподдерживаемая конструкция разметки");
                return std::nullopt;
            } else if (peek() == u'<') {
                if (sawRoot) {
                    error(u"в документе больше одного корневого элемента");
                    return std::nullopt;
                }
                root->appendChild(parseElement());
                sawRoot = true;
            } else {
                auto text = parseText();
                if (!isBlank(text->value())) {
                    error(u"текст вне корневого элемента");
                    return std::nullopt;
                }
                root->appendChild(std::move(text));
            }
            if (failed()) {
                return std::nullopt;
            }
        }

        if (!sawRoot) {
            error(u"в документе нет корневого элемента");
            return std::nullopt;
        }

        root->dirty_ = false;
        XmlDocument document;
        document.root_ = std::move(root);
        document.bom_ = bom_;
        return document;
    }

private:
    // --- scanning -------------------------------------------------------

    bool atEnd() const {
        return offset_ >= text_.size();
    }

    char16_t peek(std::size_t ahead = 0) const {
        const std::size_t index = offset_ + ahead;
        return index < text_.size() ? text_[index] : u'\0';
    }

    bool startsWith(std::u16string_view token) const {
        return text_.substr(offset_, token.size()) == token;
    }

    void advance(std::size_t count = 1) {
        for (std::size_t i = 0; i < count && offset_ < text_.size(); ++i) {
            if (text_[offset_] == u'\n') {
                ++line_;
                column_ = 1;
            } else {
                ++column_;
            }
            ++offset_;
        }
    }

    base::SourcePosition position() const {
        return base::SourcePosition{line_, column_, offset_};
    }

    base::SourceSpan spanFrom(base::SourcePosition begin) const {
        return base::SourceSpan{begin, position()};
    }

    bool failed() const {
        return failed_;
    }

    void error(std::u16string message) {
        errorAt(position(), std::move(message));
    }

    void errorAt(base::SourcePosition position, std::u16string message) {
        failed_ = true;
        if (sink_ != nullptr) {
            sink_->error(base::SourceSpan{position, position}, std::move(message));
        }
    }

    /// A well-formedness problem that does not break the tree: the source text
    /// is kept verbatim, so a lossless round-trip still works.
    void warnAt(base::SourcePosition position, std::u16string message) {
        if (sink_ != nullptr) {
            sink_->warning(base::SourceSpan{position, position}, std::move(message));
        }
    }

    static bool isBlank(std::u16string_view text) {
        for (const char16_t ch : text) {
            if (!isWhitespace(ch)) {
                return false;
            }
        }
        return true;
    }

    void skipWhitespace() {
        while (!atEnd() && isWhitespace(peek())) {
            advance();
        }
    }

    std::u16string_view slice(std::size_t from, std::size_t to) const {
        return text_.substr(from, to - from);
    }

    // --- tokens ---------------------------------------------------------

    std::u16string parseName() {
        const std::size_t start = offset_;
        while (!atEnd() && isNameChar(peek())) {
            advance();
        }
        return std::u16string(slice(start, offset_));
    }

    /// Resolves «&amp;» and «&#xA0;».  Unknown entity references are reported
    /// and kept literally, so a lossless round-trip survives them.
    std::u16string decodeEntities(std::u16string_view input, base::SourcePosition at) {
        std::u16string out;
        out.reserve(input.size());
        for (std::size_t i = 0; i < input.size(); ++i) {
            if (input[i] != u'&') {
                out += input[i];
                continue;
            }

            const std::size_t end = input.find(u';', i + 1);
            if (end == std::u16string_view::npos) {
                warnAt(at, u"незакрытая ссылка на сущность");
                out += input.substr(i);
                break;
            }

            const std::u16string_view entity = input.substr(i + 1, end - i - 1);
            if (entity == u"lt") {
                out += u'<';
            } else if (entity == u"gt") {
                out += u'>';
            } else if (entity == u"amp") {
                out += u'&';
            } else if (entity == u"quot") {
                out += u'"';
            } else if (entity == u"apos") {
                out += u'\'';
            } else if (entity.size() > 1 && entity[0] == u'#') {
                std::uint32_t code = 0;
                bool hex = false;
                std::size_t index = 1;
                if (entity[1] == u'x' || entity[1] == u'X') {
                    hex = true;
                    index = 2;
                }
                bool valid = index < entity.size();
                for (; index < entity.size() && valid; ++index) {
                    const int digit = digitValue(entity[index]);
                    if (digit < 0 || (!hex && digit >= 10)) {
                        valid = false;
                        break;
                    }
                    code = code * (hex ? 16 : 10) + static_cast<std::uint32_t>(digit);
                }
                if (valid) {
                    appendUtf8(out, code);
                } else {
                    warnAt(at, u"неверная символьная ссылка");
                    out += input.substr(i, end - i + 1);
                }
            } else {
                warnAt(at, u"неизвестная сущность «&" + std::u16string(entity) + u";»");
                out += input.substr(i, end - i + 1);
            }
            i = end;
        }
        return out;
    }

    std::unique_ptr<Node> parseText() {
        const base::SourcePosition begin = position();
        const std::size_t start = offset_;
        while (!atEnd() && peek() != u'<') {
            advance();
        }

        auto node = std::make_unique<Node>(NodeKind::Text);
        node->raw_ = std::u16string(slice(start, offset_));
        node->value_ = decodeEntities(node->raw_, begin);
        node->dirty_ = false;
        node->span_ = spanFrom(begin);
        return node;
    }

    std::unique_ptr<Node> parseComment() {
        const base::SourcePosition begin = position();
        const std::size_t start = offset_;
        advance(4); // <!--
        const std::size_t contentStart = offset_;
        while (!atEnd() && !startsWith(u"-->")) {
            advance();
        }
        if (atEnd()) {
            errorAt(begin, u"незакрытый комментарий");
            return nullptr;
        }
        auto node = std::make_unique<Node>(NodeKind::Comment);
        node->value_ = std::u16string(slice(contentStart, offset_));
        advance(3); // -->
        node->raw_ = std::u16string(slice(start, offset_));
        node->dirty_ = false;
        node->span_ = spanFrom(begin);
        return node;
    }

    std::unique_ptr<Node> parseCData() {
        const base::SourcePosition begin = position();
        const std::size_t start = offset_;
        advance(9); // <![CDATA[
        const std::size_t contentStart = offset_;
        while (!atEnd() && !startsWith(u"]]>")) {
            advance();
        }
        if (atEnd()) {
            errorAt(begin, u"незакрытая секция CDATA");
            return nullptr;
        }
        auto node = std::make_unique<Node>(NodeKind::CData);
        node->value_ = std::u16string(slice(contentStart, offset_));
        advance(3); // ]]>
        node->raw_ = std::u16string(slice(start, offset_));
        node->dirty_ = false;
        node->span_ = spanFrom(begin);
        return node;
    }

    std::unique_ptr<Node> parseProcessingInstruction() {
        const base::SourcePosition begin = position();
        const std::size_t start = offset_;
        advance(2); // <?
        auto node = std::make_unique<Node>(NodeKind::ProcessingInstruction);
        node->name_ = parseName();
        if (node->name_.empty()) {
            errorAt(begin, u"инструкция обработки без имени");
            return nullptr;
        }

        const std::size_t dataStart = offset_;
        while (!atEnd() && !startsWith(u"?>")) {
            advance();
        }
        if (atEnd()) {
            errorAt(begin, u"незакрытая инструкция обработки");
            return nullptr;
        }
        node->value_ = std::u16string(slice(dataStart, offset_));
        const std::size_t valueEnd = node->value_.size();
        while (valueEnd > 0 && isWhitespace(node->value_[valueEnd - 1])) {
            node->value_.pop_back();
        }
        if (!node->value_.empty() && isWhitespace(node->value_[0])) {
            node->value_.erase(0, 1);
        }
        advance(2); // ?>
        node->raw_ = std::u16string(slice(start, offset_));
        node->dirty_ = false;
        node->span_ = spanFrom(begin);
        return node;
    }

    std::unique_ptr<Node> parseDoctype() {
        const base::SourcePosition begin = position();
        const std::size_t start = offset_;
        advance(9); // <!DOCTYPE
        const std::size_t contentStart = offset_;
        int subsetDepth = 0;
        while (!atEnd()) {
            const char16_t ch = peek();
            if (ch == u'"' || ch == u'\'') {
                const char16_t quote = ch;
                advance();
                while (!atEnd() && peek() != quote) {
                    advance();
                }
                if (atEnd()) {
                    break;
                }
                advance();
                continue;
            }
            if (ch == u'[') {
                ++subsetDepth;
            } else if (ch == u']') {
                --subsetDepth;
            } else if (ch == u'>' && subsetDepth <= 0) {
                break;
            }
            advance();
        }
        if (atEnd()) {
            errorAt(begin, u"незакрытый DOCTYPE");
            return nullptr;
        }

        auto node = std::make_unique<Node>(NodeKind::Doctype);
        node->value_ = std::u16string(slice(contentStart, offset_));
        if (!node->value_.empty() && isWhitespace(node->value_[0])) {
            node->value_.erase(0, 1);
        }
        advance(); // >
        node->raw_ = std::u16string(slice(start, offset_));
        node->dirty_ = false;
        node->span_ = spanFrom(begin);
        return node;
    }

    std::unique_ptr<Node> parseElement() {
        const base::SourcePosition begin = position();
        const std::size_t start = offset_;
        advance(); // <
        auto element = std::make_unique<Node>(NodeKind::Element);
        element->name_ = parseName();
        if (element->name_.empty()) {
            errorAt(begin, u"элемент без имени");
            return nullptr;
        }
        if (failed()) {
            return nullptr;
        }

        bool selfClosing = false;
        while (true) {
            const std::size_t beforeWhitespace = offset_;
            skipWhitespace();
            const std::size_t whitespaceStart = beforeWhitespace;

            if (atEnd()) {
                errorAt(begin, u"незакрытая открывающая часть элемента <" + element->name_ + u">");
                return nullptr;
            }
            if (peek() == u'>') {
                element->openSuffix_ = std::u16string(slice(whitespaceStart, offset_));
                advance();
                break;
            }
            if (peek() == u'/' && peek(1) == u'>') {
                element->openSuffix_ = std::u16string(slice(whitespaceStart, offset_));
                advance(2);
                selfClosing = true;
                break;
            }
            if (peek() == u'/' || !isNameStart(peek())) {
                error(u"ожидалось имя атрибута, «>» или «/>»");
                return nullptr;
            }

            Attribute attribute;
            attribute.span.begin = position();
            const std::size_t attributeStart = whitespaceStart;
            attribute.name = parseName();
            skipWhitespace();
            if (peek() != u'=') {
                error(u"у атрибута «" + attribute.name + u"» нет значения");
                return nullptr;
            }
            advance();
            skipWhitespace();
            if (peek() != u'"' && peek() != u'\'') {
                error(u"значение атрибута «" + attribute.name + u"» без кавычек");
                return nullptr;
            }
            attribute.quote = peek();
            advance();
            const std::size_t valueStart = offset_;
            while (!atEnd() && peek() != attribute.quote) {
                advance();
            }
            if (atEnd()) {
                error(u"незакрытое значение атрибута «" + attribute.name + u"»");
                return nullptr;
            }
            const std::u16string_view rawValue = slice(valueStart, offset_);
            advance();
            attribute.value = decodeEntities(rawValue, attribute.span.begin);
            attribute.span.end = position();
            attribute.raw = std::u16string(slice(attributeStart, offset_));
            if (element->attribute(attribute.name) != nullptr) {
                error(u"повторный атрибут «" + attribute.name + u"»");
                return nullptr;
            }
            element->attributes_.push_back(std::move(attribute));
        }

        if (!selfClosing) {
            while (true) {
                if (atEnd()) {
                    errorAt(begin, u"элемент <" + element->name_ + u"> не закрыт");
                    return nullptr;
                }
                if (startsWith(u"</")) {
                    const base::SourcePosition closeBegin = position();
                    advance(2);
                    const std::u16string closeName = parseName();
                    const std::size_t suffixStart = offset_;
                    skipWhitespace();
                    if (peek() != u'>') {
                        errorAt(closeBegin, u"ожидался «>» в закрывающем теге");
                        return nullptr;
                    }
                    element->closeSuffix_ = std::u16string(slice(suffixStart, offset_));
                    advance();
                    if (closeName != element->name_) {
                        errorAt(closeBegin, u"закрывающий тег </" + closeName +
                                                u"> не совпадает с <" + element->name_ + u">");
                        return nullptr;
                    }
                    break;
                }
                if (startsWith(u"<!--")) {
                    element->appendChild(parseComment());
                } else if (startsWith(u"<![CDATA[")) {
                    element->appendChild(parseCData());
                } else if (startsWith(u"<?")) {
                    element->appendChild(parseProcessingInstruction());
                } else if (peek() == u'<') {
                    element->appendChild(parseElement());
                } else {
                    element->appendChild(parseText());
                }
                if (failed()) {
                    return nullptr;
                }
            }
        } else {
            element->emptyTag_ = true;
        }

        element->raw_ = std::u16string(slice(start, offset_));
        element->dirty_ = false;
        element->span_ = spanFrom(begin);
        return element;
    }

    std::u16string_view text_;
    base::DiagnosticSink* sink_ = nullptr;

    std::size_t offset_ = 0;
    std::uint32_t line_ = 1;
    std::uint32_t column_ = 1;
    bool bom_ = false;
    bool failed_ = false;
};

XmlDocument::XmlDocument() : root_(std::make_unique<Node>(NodeKind::Document)) {}

std::optional<XmlDocument> XmlDocument::parse(std::u16string_view text,
                                              base::DiagnosticSink* sink) {
    detailParser parser(text, sink);
    return parser.run();
}

Node* XmlDocument::documentElement() const {
    for (const auto& child : root_->children()) {
        if (child->isElement()) {
            return child.get();
        }
    }
    return nullptr;
}

std::u16string XmlDocument::serialize() const {
    std::u16string out;
    if (bom_) {
        out += u'\uFEFF';
    }
    out += v8::xml::serialize(*root_);
    return out;
}

} // namespace v8::xml
