#include "v8/bsl/lexer.h"

#include <unordered_map>
#include <utility>

#include "v8/base/string_utils.h"

namespace v8::bsl {
namespace {

bool isAsciiDigit(char16_t ch) {
    return ch >= u'0' && ch <= u'9';
}

bool isAsciiLetter(char16_t ch) {
    return (ch >= u'a' && ch <= u'z') || (ch >= u'A' && ch <= u'Z');
}

bool isCyrillicLetter(char16_t ch) {
    return (ch >= u'А' && ch <= u'я') || ch == u'Ё' || ch == u'ё';
}

bool isIdentifierStart(char16_t ch) {
    return isAsciiLetter(ch) || isCyrillicLetter(ch) || ch == u'_';
}

bool isIdentifierPart(char16_t ch) {
    return isIdentifierStart(ch) || isAsciiDigit(ch);
}

bool isWhitespace(char16_t ch) {
    return ch == u' ' || ch == u'\t' || ch == u'\r' || ch == u'\n' || ch == u'\f' || ch == u'\v' ||
           ch == u'\u00A0';
}

TokenKind keywordKind(const std::u16string& folded) {
    static const std::unordered_map<std::u16string, TokenKind> keywords = {
        {u"если", TokenKind::KwIf},
        {u"if", TokenKind::KwIf},
        {u"тогда", TokenKind::KwThen},
        {u"then", TokenKind::KwThen},
        {u"иначеесли", TokenKind::KwElseIf},
        {u"elsif", TokenKind::KwElseIf},
        {u"иначе", TokenKind::KwElse},
        {u"else", TokenKind::KwElse},
        {u"конецесли", TokenKind::KwEndIf},
        {u"endif", TokenKind::KwEndIf},
        {u"пока", TokenKind::KwWhile},
        {u"while", TokenKind::KwWhile},
        {u"цикл", TokenKind::KwDo},
        {u"do", TokenKind::KwDo},
        {u"конеццикла", TokenKind::KwEndDo},
        {u"enddo", TokenKind::KwEndDo},
        {u"для", TokenKind::KwFor},
        {u"for", TokenKind::KwFor},
        {u"каждого", TokenKind::KwEach},
        {u"each", TokenKind::KwEach},
        {u"из", TokenKind::KwIn},
        {u"in", TokenKind::KwIn},
        {u"по", TokenKind::KwTo},
        {u"to", TokenKind::KwTo},
        {u"шаг", TokenKind::KwStep},
        {u"step", TokenKind::KwStep},
        {u"процедура", TokenKind::KwProcedure},
        {u"procedure", TokenKind::KwProcedure},
        {u"конецпроцедуры", TokenKind::KwEndProcedure},
        {u"endprocedure", TokenKind::KwEndProcedure},
        {u"функция", TokenKind::KwFunction},
        {u"function", TokenKind::KwFunction},
        {u"конецфункции", TokenKind::KwEndFunction},
        {u"endfunction", TokenKind::KwEndFunction},
        {u"возврат", TokenKind::KwReturn},
        {u"return", TokenKind::KwReturn},
        {u"прервать", TokenKind::KwBreak},
        {u"break", TokenKind::KwBreak},
        {u"продолжить", TokenKind::KwContinue},
        {u"continue", TokenKind::KwContinue},
        {u"перем", TokenKind::KwVar},
        {u"var", TokenKind::KwVar},
        {u"экспорт", TokenKind::KwExport},
        {u"export", TokenKind::KwExport},
        {u"знач", TokenKind::KwVal},
        {u"val", TokenKind::KwVal},
        {u"и", TokenKind::KwAnd},
        {u"and", TokenKind::KwAnd},
        {u"или", TokenKind::KwOr},
        {u"or", TokenKind::KwOr},
        {u"не", TokenKind::KwNot},
        {u"not", TokenKind::KwNot},
        {u"истина", TokenKind::KwTrue},
        {u"true", TokenKind::KwTrue},
        {u"ложь", TokenKind::KwFalse},
        {u"false", TokenKind::KwFalse},
        {u"неопределено", TokenKind::KwUndefined},
        {u"undefined", TokenKind::KwUndefined},
        {u"null", TokenKind::KwNull},
        {u"новый", TokenKind::KwNew},
        {u"new", TokenKind::KwNew},
        {u"попытка", TokenKind::KwTry},
        {u"try", TokenKind::KwTry},
        {u"исключение", TokenKind::KwExcept},
        {u"except", TokenKind::KwExcept},
        {u"конецпопытки", TokenKind::KwEndTry},
        {u"endtry", TokenKind::KwEndTry},
        {u"вызватьисключение", TokenKind::KwRaise},
        {u"raise", TokenKind::KwRaise},
    };
    const auto it = keywords.find(folded);
    return it == keywords.end() ? TokenKind::Identifier : it->second;
}

class Scanner {
public:
    Scanner(std::u16string_view source, base::DiagnosticSink& diagnostics)
        : source_(source), diagnostics_(diagnostics) {
        if (!source_.empty() && source_.front() == u'\uFEFF') {
            index_ = 1;
        }
    }

    std::vector<Token> scan() {
        std::vector<Token> tokens;
        while (!atEnd()) {
            skipTrivia();
            if (atEnd()) {
                break;
            }
            tokens.push_back(scanToken());
        }

        Token end;
        end.kind = TokenKind::EndOfFile;
        end.span = {position(), position()};
        tokens.push_back(std::move(end));
        return tokens;
    }

private:
    bool atEnd() const {
        return index_ >= source_.size();
    }

    char16_t peek(std::size_t offset = 0) const {
        const std::size_t at = index_ + offset;
        return at < source_.size() ? source_[at] : u'\0';
    }

    char16_t advance() {
        const char16_t ch = source_[index_++];
        if (ch == u'\n') {
            ++line_;
            column_ = 1;
        } else {
            ++column_;
        }
        return ch;
    }

    base::SourcePosition position() const {
        return base::SourcePosition{line_, column_, index_};
    }

    base::SourceSpan spanFrom(base::SourcePosition begin) const {
        return base::SourceSpan{begin, position()};
    }

    std::u16string textFrom(std::size_t offset) const {
        return std::u16string(source_.substr(offset, index_ - offset));
    }

    void skipTrivia() {
        bool progressed = true;
        while (progressed && !atEnd()) {
            progressed = false;
            while (!atEnd() && isWhitespace(peek())) {
                advance();
                progressed = true;
            }
            if (peek() == u'/' && peek(1) == u'/') {
                while (!atEnd() && peek() != u'\n') {
                    advance();
                }
                progressed = true;
            } else if (peek() == u'#') {
                // Preprocessor directives are not executed in M0.
                while (!atEnd() && peek() != u'\n') {
                    advance();
                }
                progressed = true;
            } else if (peek() == u'&') {
                // Директива компиляции (`&НаКлиенте`, `&НаСервереБезКонтекста`,
                // `&НаКлиентеНаСервереБезКонтекста`) стоит отдельной строкой
                // перед объявлением процедуры.  Для разбора синтаксиса это
                // пометка строки, а не оператор: бинарного `&` в BSL нет —
                // логическое «И» пишется ключевым словом.
                while (!atEnd() && peek() != u'\n') {
                    advance();
                }
                progressed = true;
            }
        }
    }

    Token scanToken() {
        const base::SourcePosition begin = position();
        const std::size_t offset = index_;
        const char16_t ch = peek();

        if (isIdentifierStart(ch)) {
            while (!atEnd() && isIdentifierPart(peek())) {
                advance();
            }
            std::u16string text = textFrom(offset);
            const TokenKind kind = keywordKind(base::foldCase(text));
            return makeToken(kind, std::move(text), {}, begin);
        }

        if (isAsciiDigit(ch)) {
            while (!atEnd() && isAsciiDigit(peek())) {
                advance();
            }
            if (peek() == u'.' && isAsciiDigit(peek(1))) {
                advance();
                while (!atEnd() && isAsciiDigit(peek())) {
                    advance();
                }
            }
            return makeToken(TokenKind::Number, textFrom(offset), {}, begin);
        }

        if (ch == u'"') {
            return scanString(begin, offset);
        }
        if (ch == u'\'') {
            return scanDate(begin, offset);
        }

        advance();
        switch (ch) {
        case u'+':
            return makeToken(TokenKind::Plus, textFrom(offset), {}, begin);
        case u'-':
            return makeToken(TokenKind::Minus, textFrom(offset), {}, begin);
        case u'*':
            return makeToken(TokenKind::Star, textFrom(offset), {}, begin);
        case u'/':
            return makeToken(TokenKind::Slash, textFrom(offset), {}, begin);
        case u'=':
            return makeToken(TokenKind::Equals, textFrom(offset), {}, begin);
        case u'<':
            if (peek() == u'=') {
                advance();
                return makeToken(TokenKind::LessEqual, textFrom(offset), {}, begin);
            }
            if (peek() == u'>') {
                advance();
                return makeToken(TokenKind::NotEqual, textFrom(offset), {}, begin);
            }
            return makeToken(TokenKind::Less, textFrom(offset), {}, begin);
        case u'>':
            if (peek() == u'=') {
                advance();
                return makeToken(TokenKind::GreaterEqual, textFrom(offset), {}, begin);
            }
            return makeToken(TokenKind::Greater, textFrom(offset), {}, begin);
        case u'(':
            return makeToken(TokenKind::LParen, textFrom(offset), {}, begin);
        case u')':
            return makeToken(TokenKind::RParen, textFrom(offset), {}, begin);
        case u'[':
            return makeToken(TokenKind::LBracket, textFrom(offset), {}, begin);
        case u']':
            return makeToken(TokenKind::RBracket, textFrom(offset), {}, begin);
        case u',':
            return makeToken(TokenKind::Comma, textFrom(offset), {}, begin);
        case u';':
            return makeToken(TokenKind::Semicolon, textFrom(offset), {}, begin);
        case u'.':
            return makeToken(TokenKind::Dot, textFrom(offset), {}, begin);
        default:
            diagnostics_.error(spanFrom(begin), std::u16string(u"Непредусмотренный символ: ") + ch);
            return makeToken(TokenKind::EndOfFile, textFrom(offset), {}, begin);
        }
    }

    Token scanString(base::SourcePosition begin, std::size_t offset) {
        advance(); // opening quote
        std::u16string value;
        bool closed = false;
        while (!atEnd()) {
            const char16_t ch = advance();
            if (ch == u'"') {
                if (peek() == u'"') {
                    advance();
                    value.push_back(u'"');
                    continue;
                }
                closed = true;
                break;
            }
            value.push_back(ch);
        }
        if (!closed) {
            diagnostics_.error(spanFrom(begin), u"Незавершённая строковая константа");
        }
        return makeToken(TokenKind::String, textFrom(offset), std::move(value), begin);
    }

    Token scanDate(base::SourcePosition begin, std::size_t offset) {
        advance(); // opening quote
        std::u16string value;
        bool closed = false;
        while (!atEnd()) {
            const char16_t ch = advance();
            if (ch == u'\'') {
                closed = true;
                break;
            }
            value.push_back(ch);
        }
        if (!closed) {
            diagnostics_.error(spanFrom(begin), u"Незавершённая литеральная дата");
        } else {
            bool digitsOnly = true;
            for (const char16_t ch : value) {
                if (!isAsciiDigit(ch)) {
                    digitsOnly = false;
                    break;
                }
            }
            const bool validLength = value.size() == 8 || value.size() == 14;
            if (!digitsOnly || !validLength) {
                diagnostics_.error(
                    spanFrom(begin),
                    u"Литеральная дата должна содержать 8 или 14 цифр: 'ГГГГММДД[ЧЧММСС]'");
            }
        }
        return makeToken(TokenKind::Date, textFrom(offset), std::move(value), begin);
    }

    Token makeToken(TokenKind kind, std::u16string text, std::u16string literal,
                    base::SourcePosition begin) const {
        Token token;
        token.kind = kind;
        token.text = std::move(text);
        token.literal = std::move(literal);
        token.span = spanFrom(begin);
        return token;
    }

    std::u16string_view source_;
    base::DiagnosticSink& diagnostics_;
    std::size_t index_ = 0;
    std::uint32_t line_ = 1;
    std::uint32_t column_ = 1;
};

} // namespace

std::vector<Token> tokenize(std::u16string_view source, base::DiagnosticSink& diagnostics) {
    return Scanner(source, diagnostics).scan();
}

const char* tokenKindName(TokenKind kind) {
    switch (kind) {
    case TokenKind::EndOfFile:
        return "EndOfFile";
    case TokenKind::Identifier:
        return "Identifier";
    case TokenKind::Number:
        return "Number";
    case TokenKind::String:
        return "String";
    case TokenKind::Date:
        return "Date";
    case TokenKind::KwIf:
        return "KwIf";
    case TokenKind::KwThen:
        return "KwThen";
    case TokenKind::KwElseIf:
        return "KwElseIf";
    case TokenKind::KwElse:
        return "KwElse";
    case TokenKind::KwEndIf:
        return "KwEndIf";
    case TokenKind::KwWhile:
        return "KwWhile";
    case TokenKind::KwDo:
        return "KwDo";
    case TokenKind::KwEndDo:
        return "KwEndDo";
    case TokenKind::KwFor:
        return "KwFor";
    case TokenKind::KwEach:
        return "KwEach";
    case TokenKind::KwIn:
        return "KwIn";
    case TokenKind::KwTo:
        return "KwTo";
    case TokenKind::KwStep:
        return "KwStep";
    case TokenKind::KwProcedure:
        return "KwProcedure";
    case TokenKind::KwEndProcedure:
        return "KwEndProcedure";
    case TokenKind::KwFunction:
        return "KwFunction";
    case TokenKind::KwEndFunction:
        return "KwEndFunction";
    case TokenKind::KwReturn:
        return "KwReturn";
    case TokenKind::KwBreak:
        return "KwBreak";
    case TokenKind::KwContinue:
        return "KwContinue";
    case TokenKind::KwVar:
        return "KwVar";
    case TokenKind::KwExport:
        return "KwExport";
    case TokenKind::KwVal:
        return "KwVal";
    case TokenKind::KwAnd:
        return "KwAnd";
    case TokenKind::KwOr:
        return "KwOr";
    case TokenKind::KwNot:
        return "KwNot";
    case TokenKind::KwTrue:
        return "KwTrue";
    case TokenKind::KwFalse:
        return "KwFalse";
    case TokenKind::KwUndefined:
        return "KwUndefined";
    case TokenKind::KwNull:
        return "KwNull";
    case TokenKind::KwNew:
        return "KwNew";
    case TokenKind::KwTry:
        return "KwTry";
    case TokenKind::KwExcept:
        return "KwExcept";
    case TokenKind::KwEndTry:
        return "KwEndTry";
    case TokenKind::KwRaise:
        return "KwRaise";
    case TokenKind::Plus:
        return "Plus";
    case TokenKind::Minus:
        return "Minus";
    case TokenKind::Star:
        return "Star";
    case TokenKind::Slash:
        return "Slash";
    case TokenKind::Equals:
        return "Equals";
    case TokenKind::NotEqual:
        return "NotEqual";
    case TokenKind::Less:
        return "Less";
    case TokenKind::LessEqual:
        return "LessEqual";
    case TokenKind::Greater:
        return "Greater";
    case TokenKind::GreaterEqual:
        return "GreaterEqual";
    case TokenKind::LParen:
        return "LParen";
    case TokenKind::RParen:
        return "RParen";
    case TokenKind::LBracket:
        return "LBracket";
    case TokenKind::RBracket:
        return "RBracket";
    case TokenKind::Comma:
        return "Comma";
    case TokenKind::Semicolon:
        return "Semicolon";
    case TokenKind::Dot:
        return "Dot";
    }
    return "Unknown";
}

} // namespace v8::bsl
