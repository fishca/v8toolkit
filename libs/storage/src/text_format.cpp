#include "text_format.h"

#include <cstring>

namespace v8::storage::internal {
namespace {

bool fail(std::u16string* error, const char* text) {
    if (error != nullptr) {
        *error = std::u16string(text, text + std::strlen(text));
    }
    return false;
}

class Parser {
public:
    explicit Parser(std::string_view text) : text_(text) {
        // Skip a UTF-8 BOM: 1C writes one in some descriptor versions.
        if (text_.size() >= 3 && static_cast<unsigned char>(text_[0]) == 0xEF &&
            static_cast<unsigned char>(text_[1]) == 0xBB &&
            static_cast<unsigned char>(text_[2]) == 0xBF) {
            pos_ = 3;
        }
    }

    bool parseValue(TextNode& out, std::u16string* error) {
        skipSpace();
        if (pos_ >= text_.size()) {
            return fail(error, "Неожиданный конец текста описания");
        }
        const char ch = text_[pos_];
        if (ch == '{') {
            return parseList(out, error);
        }
        if (ch == '"') {
            out.kind = TextNode::Kind::String;
            return parseString(out.value, error);
        }
        return parseScalar(out, error);
    }

    bool atEnd() {
        skipSpace();
        return pos_ >= text_.size();
    }

private:
    void skipSpace() {
        while (pos_ < text_.size()) {
            const char ch = text_[pos_];
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool parseList(TextNode& out, std::u16string* error) {
        out.kind = TextNode::Kind::List;
        ++pos_; // '{'
        for (;;) {
            skipSpace();
            if (pos_ >= text_.size()) {
                return fail(error, "Незакрытый список в тексте описания");
            }
            if (text_[pos_] == '}') {
                ++pos_;
                return true;
            }
            TextNode child;
            if (!parseValue(child, error)) {
                return false;
            }
            out.children.push_back(std::move(child));

            skipSpace();
            if (pos_ >= text_.size()) {
                return fail(error, "Незакрытый список в тексте описания");
            }
            if (text_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (text_[pos_] == '}') {
                ++pos_;
                return true;
            }
            return fail(error, "Ожидалась запятая или закрывающая скобка в тексте описания");
        }
    }

    bool parseString(std::string& out, std::u16string* error) {
        ++pos_; // opening quote
        for (;;) {
            if (pos_ >= text_.size()) {
                return fail(error, "Незакрытая строка в тексте описания");
            }
            const char ch = text_[pos_++];
            if (ch == '"') {
                if (pos_ < text_.size() && text_[pos_] == '"') {
                    out.push_back('"');
                    ++pos_;
                    continue;
                }
                return true;
            }
            out.push_back(ch);
        }
    }

    bool parseScalar(TextNode& out, std::u16string* error) {
        const std::size_t start = pos_;
        while (pos_ < text_.size()) {
            const char ch = text_[pos_];
            if (ch == ',' || ch == '}' || ch == '{' || ch == ' ' || ch == '\t' || ch == '\r' ||
                ch == '\n') {
                break;
            }
            ++pos_;
        }
        if (pos_ == start) {
            return fail(error, "Пустое значение в тексте описания");
        }
        out.value.assign(text_.substr(start, pos_ - start));
        out.kind = looksLikeNumber(out.value) ? TextNode::Kind::Number : TextNode::Kind::String;
        return true;
    }

    static bool looksLikeNumber(std::string_view value) {
        std::size_t i = 0;
        if (i < value.size() && value[i] == '-') {
            ++i;
        }
        if (i >= value.size()) {
            return false;
        }
        bool digits = false;
        for (; i < value.size(); ++i) {
            if (value[i] < '0' || value[i] > '9') {
                return false;
            }
            digits = true;
        }
        return digits;
    }

    std::string_view text_;
    std::size_t pos_ = 0;
};

} // namespace

std::optional<TextNode> parseText(std::string_view text, std::u16string* error) {
    Parser parser(text);
    TextNode root;
    TextNode value;
    if (!parser.parseValue(value, error)) {
        return std::nullopt;
    }
    if (!parser.atEnd()) {
        fail(error, "Лишние символы после описания таблицы");
        return std::nullopt;
    }
    // Descriptors are a single outer list; keep a wrapper so callers always see
    // the same shape even for malformed single-value input.
    root.kind = TextNode::Kind::List;
    root.children.push_back(std::move(value));
    return root;
}

} // namespace v8::storage::internal
