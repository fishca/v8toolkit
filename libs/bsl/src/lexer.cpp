#include "v8/bsl/lexer.h"

#include <algorithm>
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

bool allDigits(std::u16string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(),
                                        [](char16_t ch) { return isAsciiDigit(ch); });
}

/// Формы литеральной даты платформы.  Замер корпуса (ADR-0194, 2 000 модулей,
/// 214 литералов): 8 цифр — 167, 14 — 28, 12 — 4, с разделителями — единицы
/// (`'0001-01-01'`, `'0001,01,01'`).  Цифры значимы, разделители — нет.
bool isValidDateLiteral(std::u16string_view text) {
    if (allDigits(text)) {
        return text.size() == 8 || text.size() == 12 || text.size() == 14;
    }
    // ГГГГ-ММ-ДД[<T|пробел>ЧЧ:ММ[:СС]]
    const std::size_t dateLength = 10;
    if (text.size() >= dateLength) {
        const std::u16string_view date = text.substr(0, dateLength);
        const bool dateOk = isAsciiDigit(date[0]) && isAsciiDigit(date[1]) &&
                            isAsciiDigit(date[2]) && isAsciiDigit(date[3]) && date[4] == u'-' &&
                            isAsciiDigit(date[5]) && isAsciiDigit(date[6]) && date[7] == u'-' &&
                            isAsciiDigit(date[8]) && isAsciiDigit(date[9]);
        if (dateOk) {
            if (text.size() == dateLength) {
                return true;
            }
            const char16_t separator = text[dateLength];
            if (separator != u'T' && separator != u' ') {
                return false;
            }
            const std::u16string_view time = text.substr(dateLength + 1);
            const bool timeOk = (time.size() == 5 || time.size() == 8) &&
                                isAsciiDigit(time[0]) && isAsciiDigit(time[1]) && time[2] == u':' &&
                                isAsciiDigit(time[3]) && isAsciiDigit(time[4]) &&
                                (time.size() == 5 ||
                                 (time[5] == u':' && isAsciiDigit(time[6]) && isAsciiDigit(time[7])));
            return timeOk;
        }
    }
    // ГГГГ,ММ,ДД и ГГГГ.ММ.ДД — то же правило разделителя, что и у ISO-формы.
    if (text.size() == 10) {
        const bool dateOk = isAsciiDigit(text[0]) && isAsciiDigit(text[1]) &&
                            isAsciiDigit(text[2]) && isAsciiDigit(text[3]) &&
                            (text[4] == u',' || text[4] == u'.') && isAsciiDigit(text[5]) &&
                            isAsciiDigit(text[6]) && text[7] == text[4] &&
                            isAsciiDigit(text[8]) && isAsciiDigit(text[9]);
        if (dateOk) {
            return true;
        }
    }
    return false;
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
        {u"асинх", TokenKind::KwAsync},
        {u"async", TokenKind::KwAsync},
        {u"ждать", TokenKind::KwAwait},
        {u"await", TokenKind::KwAwait},
        {u"выполнить", TokenKind::KwExecute},
        {u"execute", TokenKind::KwExecute},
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
            } else if (peek() == u'.' && !isIdentifierStart(peek(1))) {
                // Число с точкой без дробной части: `0.`, `1.` — так пишет
                // сгенерированный код корпуса (`Если Приход[...] < 0. Тогда`).
                advance();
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
        case u'%':
            return makeToken(TokenKind::Percent, textFrom(offset), {}, begin);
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
        case u'?':
            return makeToken(TokenKind::Question, textFrom(offset), {}, begin);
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
            const char16_t ch = peek();
            if (ch == u'"') {
                advance();
                if (peek() == u'"') {
                    advance();
                    value.push_back(u'"');
                    continue;
                }
                closed = true;
                break;
            }
            value.push_back(advance());
            if (ch == u'\n') {
                // Перевод строки внутри литерала (многострочный текст запроса).
                // Строки-комментарии `//` между строками запроса платформа
                // принимает (ADR-0194): они пропускаются и в текст не входят.
                skipCommentLineInsideLiteral();
            }
        }
        if (!closed) {
            diagnostics_.error(spanFrom(begin), u"Незавершённая строковая константа");
        }
        return makeToken(TokenKind::String, textFrom(offset), std::move(value), begin);
    }

    /// Стоя на начале физической строки внутри литерала, пропускает строку,
    /// если она — комментарий `//`, до перевода строки (его обработает цикл).
    void skipCommentLineInsideLiteral() {
        std::size_t lookahead = index_;
        while (lookahead < source_.size()) {
            const char16_t ch = source_[lookahead];
            if (ch == u' ' || ch == u'\t' || ch == u'\f' || ch == u'\v') {
                ++lookahead;
                continue;
            }
            break;
        }
        if (lookahead + 1 >= source_.size() || source_[lookahead] != u'/' ||
            source_[lookahead + 1] != u'/') {
            return;
        }
        while (!atEnd() && peek() != u'\n') {
            advance();
        }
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
        } else if (!isValidDateLiteral(value)) {
            diagnostics_.error(spanFrom(begin),
                               u"Литеральная дата должна быть записана как "
                               u"'ГГГГММДД', 'ГГГГММДДЧЧММ' или 'ГГГГММДДЧЧММСС' "
                               u"(допустимы разделители: 'ГГГГ-ММ-ДД', "
                               u"'ГГГГ,ММ,ДД', 'ГГГГ.ММ.ДД', "
                               u"'ГГГГ-ММ-ДДTЧЧ:ММ:СС')");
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
    case TokenKind::KwAsync:
        return "KwAsync";
    case TokenKind::KwAwait:
        return "KwAwait";
    case TokenKind::KwExecute:
        return "KwExecute";
    case TokenKind::Plus:
        return "Plus";
    case TokenKind::Minus:
        return "Minus";
    case TokenKind::Star:
        return "Star";
    case TokenKind::Slash:
        return "Slash";
    case TokenKind::Percent:
        return "Percent";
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
    case TokenKind::Question:
        return "Question";
    }
    return "Unknown";
}

} // namespace v8::bsl
