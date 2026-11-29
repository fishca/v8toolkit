#include <string>
#include <vector>

#include "test_framework.h"
#include "v8/base/diagnostic.h"
#include "v8/bsl/lexer.h"

using v8::base::DiagnosticSink;
using v8::bsl::Token;
using v8::bsl::TokenKind;

namespace {

bool hasToken(const std::vector<Token>& tokens, TokenKind kind) {
    for (const Token& token : tokens) {
        if (token.kind == kind) {
            return true;
        }
    }
    return false;
}

} // namespace

V8_TEST(lexer_russian_keywords_are_case_insensitive) {
    DiagnosticSink diagnostics;
    const std::vector<Token> tokens =
        v8::bsl::tokenize(u"ЕСЛИ Истина ТОГДА Сообщить(\"Привет\"); КОНЕЦЕСЛИ;", diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(hasToken(tokens, TokenKind::KwIf));
    CHECK(hasToken(tokens, TokenKind::KwThen));
    CHECK(hasToken(tokens, TokenKind::KwEndIf));
    CHECK(hasToken(tokens, TokenKind::KwTrue));
    CHECK(hasToken(tokens, TokenKind::Identifier));
}

V8_TEST(lexer_english_keyword_synonyms) {
    DiagnosticSink diagnostics;
    const std::vector<Token> tokens =
        v8::bsl::tokenize(u"If True Then Message(\"Hi\"); EndIf;", diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(hasToken(tokens, TokenKind::KwIf));
    CHECK(hasToken(tokens, TokenKind::KwTrue));
    CHECK(hasToken(tokens, TokenKind::KwEndIf));
}

V8_TEST(lexer_strings_comments_dates) {
    DiagnosticSink diagnostics;
    const std::vector<Token> tokens = v8::bsl::tokenize(uR"(// комментарий
Строка = "Он сказал: ""Привет""";
Дата = '20240515103000';
Число = 12.5;
)",
                                                        diagnostics);
    CHECK(!diagnostics.hasErrors());

    bool foundString = false;
    bool foundDate = false;
    bool foundNumber = false;
    for (const Token& token : tokens) {
        if (token.kind == TokenKind::String) {
            foundString = true;
            CHECK_EQ(token.literal, u"Он сказал: \"Привет\"");
        }
        if (token.kind == TokenKind::Date) {
            foundDate = true;
            CHECK_EQ(token.literal, u"20240515103000");
        }
        if (token.kind == TokenKind::Number) {
            foundNumber = true;
            CHECK_EQ(token.text, u"12.5");
        }
    }
    CHECK(foundString);
    CHECK(foundDate);
    CHECK(foundNumber);
}

V8_TEST(lexer_reports_unterminated_string) {
    DiagnosticSink diagnostics;
    (void)v8::bsl::tokenize(u"Сообщить(\"не закрыто);", diagnostics);
    CHECK(diagnostics.hasErrors());
}

V8_TEST(lexer_skips_preprocessor_directives) {
    DiagnosticSink diagnostics;
    const std::vector<Token> tokens =
        v8::bsl::tokenize(u"#Область Тест\nА = 1;\n#КонецОбласти\n", diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(hasToken(tokens, TokenKind::Identifier));
    CHECK(hasToken(tokens, TokenKind::Semicolon));
}
