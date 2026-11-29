#pragma once

#include <string>
#include <string_view>

#include "v8/base/diagnostic.h"

namespace v8::bsl {

enum class TokenKind {
    EndOfFile,
    Identifier,
    Number,
    String,
    Date,

    KwIf,
    KwThen,
    KwElseIf,
    KwElse,
    KwEndIf,
    KwWhile,
    KwDo,
    KwEndDo,
    KwFor,
    KwEach,
    KwIn,
    KwTo,
    KwStep,
    KwProcedure,
    KwEndProcedure,
    KwFunction,
    KwEndFunction,
    KwReturn,
    KwBreak,
    KwContinue,
    KwVar,
    KwExport,
    KwVal,
    KwAnd,
    KwOr,
    KwNot,
    KwTrue,
    KwFalse,
    KwUndefined,
    KwNull,
    KwNew,
    KwTry,
    KwExcept,
    KwEndTry,
    KwRaise,

    Plus,
    Minus,
    Star,
    Slash,
    Equals,
    NotEqual,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
    LParen,
    RParen,
    LBracket,
    RBracket,
    Comma,
    Semicolon,
    Dot,
};

struct Token {
    TokenKind kind = TokenKind::EndOfFile;
    /// Original lexeme: identifiers keep their case, numbers keep their text.
    std::u16string text;
    /// Decoded contents for String and Date tokens.
    std::u16string literal;
    base::SourceSpan span;
};

/// Stable ASCII name used by tooling (`v8tool lex`).
const char* tokenKindName(TokenKind kind);

} // namespace v8::bsl
