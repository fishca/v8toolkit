#include "v8/bsl/parser.h"

#include <algorithm>
#include <initializer_list>
#include <optional>
#include <utility>

#include "v8/base/decimal.h"
#include "v8/base/string_utils.h"

namespace v8::bsl {
namespace {

struct ParseError {};

struct BinaryInfo {
    int precedence = 0;
    BinaryOp op = BinaryOp::Add;
};

std::optional<BinaryInfo> binaryInfo(TokenKind kind) {
    switch (kind) {
    case TokenKind::KwOr:
        return BinaryInfo{1, BinaryOp::Or};
    case TokenKind::KwAnd:
        return BinaryInfo{2, BinaryOp::And};
    case TokenKind::Equals:
        return BinaryInfo{3, BinaryOp::Equal};
    case TokenKind::NotEqual:
        return BinaryInfo{3, BinaryOp::NotEqual};
    case TokenKind::Less:
        return BinaryInfo{3, BinaryOp::Less};
    case TokenKind::LessEqual:
        return BinaryInfo{3, BinaryOp::LessEqual};
    case TokenKind::Greater:
        return BinaryInfo{3, BinaryOp::Greater};
    case TokenKind::GreaterEqual:
        return BinaryInfo{3, BinaryOp::GreaterEqual};
    case TokenKind::Plus:
        return BinaryInfo{4, BinaryOp::Add};
    case TokenKind::Minus:
        return BinaryInfo{4, BinaryOp::Sub};
    case TokenKind::Star:
        return BinaryInfo{5, BinaryOp::Mul};
    case TokenKind::Slash:
        return BinaryInfo{5, BinaryOp::Div};
    case TokenKind::Percent:
        return BinaryInfo{5, BinaryOp::Mod};
    default:
        return std::nullopt;
    }
}

class Parser {
public:
    Parser(std::vector<Token> tokens, base::DiagnosticSink& diagnostics)
        : tokens_(std::move(tokens)), diagnostics_(diagnostics) {}

    std::unique_ptr<Module> parse() {
        auto module = std::make_unique<Module>();
        while (!check(TokenKind::EndOfFile)) {
            if (match(TokenKind::Semicolon)) {
                continue;
            }
            // `Асинх` — пометка асинхронной процедуры перед объявлением.
            // В синхронной модели проекта она на разбор не влияет.
            (void)match(TokenKind::KwAsync);
            if (check(TokenKind::KwProcedure) || check(TokenKind::KwFunction)) {
                module->statements.push_back(parseProcedure());
            } else {
                module->statements.push_back(parseStatement());
            }
        }
        if (diagnostics_.hasErrors()) {
            return nullptr;
        }
        return module;
    }

private:
    const Token& current() const {
        return tokens_[index_];
    }

    const Token& peek(std::size_t offset) const {
        const std::size_t position = std::min(index_ + offset, tokens_.size() - 1);
        return tokens_[position];
    }

    const Token& previous() const {
        return tokens_[index_ - 1];
    }

    bool check(TokenKind kind) const {
        return current().kind == kind;
    }

    bool match(TokenKind kind) {
        if (!check(kind)) {
            return false;
        }
        advance();
        return true;
    }

    const Token& advance() {
        if (!check(TokenKind::EndOfFile)) {
            ++index_;
        }
        return tokens_[index_ - 1];
    }

    [[noreturn]] void fail(std::u16string message, const Token& token) {
        diagnostics_.error(token.span, std::move(message));
        throw ParseError{};
    }

    const Token& expect(TokenKind kind, std::u16string message) {
        if (!check(kind)) {
            fail(std::move(message), current());
        }
        return advance();
    }

    template <typename T>
    std::unique_ptr<T> finish(std::unique_ptr<T> node, const base::SourcePosition& begin) {
        node->span = base::SourceSpan{begin, previous().span.end};
        return node;
    }

    /// Свойства и методы после точки могут совпадать с ключевыми словами:
    /// `Обработчик.Процедура`, `КодВозвратаДиалога.Прервать`, `Строка.Шаг`,
    /// `Параметры.Значение`.  Контекст после '.' однозначен, поэтому имя
    /// принимается любым идентификатором или ключевым словом.
    static bool isNameToken(TokenKind kind) {
        switch (kind) {
        case TokenKind::Identifier:
            return true;
        default:
            return kind >= TokenKind::KwIf && kind <= TokenKind::KwExecute;
        }
    }

    const Token& expectName(std::u16string message) {
        if (!isNameToken(current().kind)) {
            fail(std::move(message), current());
        }
        return advance();
    }

    /// Имя параметра и переменной цикла: контекстные ключевые слова
    /// зарезервированными не являются — в корпусе есть
    /// `Процедура НастроитьФормуПоШагу(Шаг)` и `Для Шаг = 1 По Отступ Цикл`.
    static bool isContextualNameToken(TokenKind kind) {
        switch (kind) {
        case TokenKind::Identifier:
        case TokenKind::KwStep:
        case TokenKind::KwVal:
        case TokenKind::KwEach:
        case TokenKind::KwIn:
        case TokenKind::KwTo:
        case TokenKind::KwExport:
            return true;
        default:
            return false;
        }
    }

    const Token& expectContextualName(std::u16string message) {
        if (!isContextualNameToken(current().kind)) {
            fail(std::move(message), current());
        }
        return advance();
    }

    bool atBlockEnd(std::initializer_list<TokenKind> stops) const {
        if (check(TokenKind::EndOfFile)) {
            return true;
        }
        return std::any_of(stops.begin(), stops.end(),
                           [this](TokenKind kind) { return check(kind); });
    }

    StmtList parseBlock(std::initializer_list<TokenKind> stops) {
        StmtList body;
        while (!atBlockEnd(stops)) {
            if (match(TokenKind::Semicolon)) {
                continue;
            }
            if (check(TokenKind::KwProcedure) || check(TokenKind::KwFunction)) {
                fail(u"Вложенные процедуры и функции не поддерживаются", current());
            }
            body.push_back(parseStatement());
        }
        return body;
    }

    std::unique_ptr<ProcDecl> parseProcedure() {
        const base::SourcePosition begin = current().span.begin;
        const bool isFunction = match(TokenKind::KwFunction);
        if (!isFunction) {
            (void)expect(TokenKind::KwProcedure, u"Ожидалось ключевое слово Процедура");
        }

        auto procedure = std::make_unique<ProcDecl>();
        procedure->isFunction = isFunction;
        procedure->name =
            expect(TokenKind::Identifier, u"Ожидалось имя процедуры или функции").text;

        (void)expect(TokenKind::LParen, u"Ожидалась открывающая скобка");
        if (!check(TokenKind::RParen)) {
            while (true) {
                (void)match(TokenKind::KwVal);
                Param param;
                param.name = expectContextualName(u"Ожидалось имя параметра").text;
                if (match(TokenKind::Equals)) {
                    param.defaultValue = parseExpression();
                }
                procedure->params.push_back(std::move(param));
                if (!match(TokenKind::Comma)) {
                    break;
                }
            }
        }
        (void)expect(TokenKind::RParen, u"Ожидалась закрывающая скобка");
        (void)match(TokenKind::KwExport);

        procedure->body = parseBlock({TokenKind::KwEndProcedure, TokenKind::KwEndFunction});
        (void)expect(isFunction ? TokenKind::KwEndFunction : TokenKind::KwEndProcedure,
                     isFunction ? u"Ожидалось ключевое слово КонецФункции"
                                : u"Ожидалось ключевое слово КонецПроцедуры");

        return finish(std::move(procedure), begin);
    }

    StmtPtr parseStatement() {
        switch (current().kind) {
        case TokenKind::KwIf:
            return parseIf();
        case TokenKind::KwWhile:
            return parseWhile();
        case TokenKind::KwFor:
            return parseFor();
        case TokenKind::KwReturn:
            return parseReturn();
        case TokenKind::KwBreak:
            return parseBreak();
        case TokenKind::KwContinue:
            return parseContinue();
        case TokenKind::KwVar:
            return parseVar();
        case TokenKind::KwTry:
            return parseTry();
        case TokenKind::KwRaise:
            return parseRaise();
        case TokenKind::KwExecute:
            return parseExecute();
        case TokenKind::KwProcedure:
        case TokenKind::KwFunction:
            fail(u"Вложенные процедуры и функции не поддерживаются", current());
        default:
            return parseExpressionOrAssignment();
        }
    }

    StmtPtr parseIf() {
        const base::SourcePosition begin = current().span.begin;
        advance(); // Если

        auto statement = std::make_unique<IfStmt>();
        while (true) {
            IfBranch branch;
            branch.condition = parseExpression();
            (void)expect(TokenKind::KwThen, u"Ожидалось ключевое слово Тогда");
            branch.body = parseBlock({TokenKind::KwElseIf, TokenKind::KwElse, TokenKind::KwEndIf});
            branch.span = base::SourceSpan{branch.condition->span.begin, previous().span.end};
            statement->branches.push_back(std::move(branch));

            if (match(TokenKind::KwElseIf)) {
                continue;
            }
            if (match(TokenKind::KwElse)) {
                statement->elseBody = parseBlock({TokenKind::KwEndIf});
            }
            break;
        }
        (void)expect(TokenKind::KwEndIf, u"Ожидалось ключевое слово КонецЕсли");
        return finish(std::move(statement), begin);
    }

    StmtPtr parseWhile() {
        const base::SourcePosition begin = current().span.begin;
        advance(); // Пока

        auto statement = std::make_unique<WhileStmt>();
        statement->condition = parseExpression();
        (void)expect(TokenKind::KwDo, u"Ожидалось ключевое слово Цикл");
        statement->body = parseBlock({TokenKind::KwEndDo});
        (void)expect(TokenKind::KwEndDo, u"Ожидалось ключевое слово КонецЦикла");
        return finish(std::move(statement), begin);
    }

    StmtPtr parseFor() {
        const base::SourcePosition begin = current().span.begin;
        advance(); // Для

        if (match(TokenKind::KwEach)) {
            auto statement = std::make_unique<ForEachStmt>();
            statement->variable =
                expectContextualName(u"Ожидалось имя переменной цикла").text;
            (void)expect(TokenKind::KwIn, u"Ожидалось ключевое слово Из");
            statement->collection = parseExpression();
            (void)expect(TokenKind::KwDo, u"Ожидалось ключевое слово Цикл");
            statement->body = parseBlock({TokenKind::KwEndDo});
            (void)expect(TokenKind::KwEndDo, u"Ожидалось ключевое слово КонецЦикла");
            return finish(std::move(statement), begin);
        }

        auto statement = std::make_unique<ForStmt>();
        statement->variable = expectContextualName(u"Ожидалось имя переменной цикла").text;
        (void)expect(TokenKind::Equals, u"Ожидался знак '='");
        statement->from = parseExpression();
        (void)expect(TokenKind::KwTo, u"Ожидалось ключевое слово По");
        statement->to = parseExpression();
        if (match(TokenKind::KwStep)) {
            statement->step = parseExpression();
        }
        (void)expect(TokenKind::KwDo, u"Ожидалось ключевое слово Цикл");
        statement->body = parseBlock({TokenKind::KwEndDo});
        (void)expect(TokenKind::KwEndDo, u"Ожидалось ключевое слово КонецЦикла");
        return finish(std::move(statement), begin);
    }

    StmtPtr parseReturn() {
        const base::SourcePosition begin = current().span.begin;
        advance(); // Возврат

        auto statement = std::make_unique<ReturnStmt>();
        if (!check(TokenKind::Semicolon) &&
            !atBlockEnd({TokenKind::KwEndIf, TokenKind::KwElse, TokenKind::KwElseIf,
                         TokenKind::KwEndDo, TokenKind::KwEndProcedure,
                         TokenKind::KwEndFunction, TokenKind::KwExcept,
                         TokenKind::KwEndTry})) {
            statement->value = parseExpression();
        }
        consumeTerminator();
        return finish(std::move(statement), begin);
    }

    StmtPtr parseBreak() {
        const base::SourcePosition begin = current().span.begin;
        advance();
        consumeTerminator();
        return finish(std::make_unique<BreakStmt>(), begin);
    }

    StmtPtr parseContinue() {
        const base::SourcePosition begin = current().span.begin;
        advance();
        consumeTerminator();
        return finish(std::make_unique<ContinueStmt>(), begin);
    }

    StmtPtr parseTry() {
        const base::SourcePosition begin = current().span.begin;
        advance(); // Попытка

        auto statement = std::make_unique<TryStmt>();
        statement->body = parseBlock({TokenKind::KwExcept, TokenKind::KwEndTry});
        if (match(TokenKind::KwExcept)) {
            statement->handlerSpan = previous().span;
            statement->handler = parseBlock({TokenKind::KwEndTry});
        }
        (void)expect(TokenKind::KwEndTry, u"Ожидалось ключевое слово КонецПопытки");
        return finish(std::move(statement), begin);
    }

    StmtPtr parseRaise() {
        const base::SourcePosition begin = current().span.begin;
        advance(); // ВызватьИсключение

        auto statement = std::make_unique<RaiseStmt>();
        if (check(TokenKind::LParen)) {
            // Форма метода: `ВызватьИсключение(Текст, КатегорияОшибки, …)`.
            // Первый аргумент — текст ошибки; остальные (категория, информация
            // об ошибке) проект пока не хранит.
            advance();
            std::vector<ExprPtr> arguments;
            parseCallArguments(arguments);
            (void)expect(TokenKind::RParen, u"Ожидалась закрывающая скобка");
            if (!arguments.empty() && arguments.front() != nullptr) {
                statement->value = std::move(arguments.front());
            }
            consumeTerminator();
            return finish(std::move(statement), begin);
        }
        if (!check(TokenKind::Semicolon) &&
            !atBlockEnd({TokenKind::KwEndIf, TokenKind::KwElse, TokenKind::KwElseIf,
                         TokenKind::KwEndDo, TokenKind::KwEndProcedure,
                         TokenKind::KwEndFunction, TokenKind::KwExcept,
                         TokenKind::KwEndTry})) {
            statement->value = parseExpression();
        }
        consumeTerminator();
        return finish(std::move(statement), begin);
    }

    StmtPtr parseExecute() {
        const base::SourcePosition begin = current().span.begin;
        advance(); // Выполнить

        auto statement = std::make_unique<ExecuteStmt>();
        statement->code = parseExpression();
        consumeTerminator();
        return finish(std::move(statement), begin);
    }

    StmtPtr parseVar() {
        const base::SourcePosition begin = current().span.begin;
        advance(); // Перем

        auto statement = std::make_unique<VarDeclStmt>();
        while (true) {
            statement->names.push_back(
                expect(TokenKind::Identifier, u"Ожидалось имя переменной").text);
            if (!match(TokenKind::Comma)) {
                break;
            }
        }
        (void)match(TokenKind::KwExport);
        consumeTerminator();
        return finish(std::move(statement), begin);
    }

    StmtPtr parseExpressionOrAssignment() {
        const base::SourcePosition begin = current().span.begin;
        ExprPtr first = parseUnary();

        if (check(TokenKind::Equals) && isAssignable(*first)) {
            advance(); // '='
            auto statement = std::make_unique<AssignStmt>();
            statement->target = std::move(first);
            statement->value = parseExpression();
            consumeTerminator();
            return finish(std::move(statement), begin);
        }

        auto statement = std::make_unique<ExprStmt>();
        statement->expression = parseBinary(std::move(first), 0);
        consumeTerminator();
        return finish(std::move(statement), begin);
    }

    void consumeTerminator() {
        if (match(TokenKind::Semicolon)) {
            return;
        }
        switch (current().kind) {
        case TokenKind::EndOfFile:
        case TokenKind::KwEndIf:
        case TokenKind::KwElse:
        case TokenKind::KwElseIf:
        case TokenKind::KwEndDo:
        case TokenKind::KwEndProcedure:
        case TokenKind::KwEndFunction:
        case TokenKind::KwExcept:
        case TokenKind::KwEndTry:
            return;
        default:
            fail(u"Ожидался символ ';'", current());
        }
    }

    static bool isAssignable(const Expr& expression) {
        return dynamic_cast<const NameExpr*>(&expression) != nullptr ||
               dynamic_cast<const MemberExpr*>(&expression) != nullptr ||
               dynamic_cast<const IndexExpr*>(&expression) != nullptr;
    }

    ExprPtr parseExpression() {
        return parseBinary(parseUnary(), 0);
    }

    ExprPtr parseBinary(ExprPtr lhs, int minPrecedence) {
        while (true) {
            const std::optional<BinaryInfo> info = binaryInfo(current().kind);
            if (!info.has_value() || info->precedence < minPrecedence) {
                break;
            }
            const Token& opToken = advance();
            ExprPtr rhs = parseBinary(parseUnary(), info->precedence + 1);

            auto node = std::make_unique<BinaryExpr>();
            node->op = info->op;
            node->span = base::SourceSpan{lhs->span.begin, rhs->span.end};
            node->lhs = std::move(lhs);
            node->rhs = std::move(rhs);
            (void)opToken;
            lhs = std::move(node);
        }
        return lhs;
    }

    ExprPtr parseUnary() {
        const base::SourcePosition begin = current().span.begin;
        if (match(TokenKind::Minus)) {
            auto node = std::make_unique<UnaryExpr>();
            node->op = UnaryOp::Minus;
            node->operand = parseUnary();
            return finish(std::move(node), begin);
        }
        if (match(TokenKind::Plus)) {
            auto node = std::make_unique<UnaryExpr>();
            node->op = UnaryOp::Plus;
            node->operand = parseUnary();
            return finish(std::move(node), begin);
        }
        if (match(TokenKind::KwNot)) {
            auto node = std::make_unique<UnaryExpr>();
            node->op = UnaryOp::Not;
            node->operand = parseUnary();
            return finish(std::move(node), begin);
        }
        if (match(TokenKind::KwAwait)) {
            // `Ждать` — ожидание обещания.  Модель проекта синхронная, поэтому
            // значение выражения берётся как есть.
            return parseUnary();
        }
        return parsePostfix(parsePrimary());
    }

    ExprPtr parsePrimary() {
        const Token& token = current();
        switch (token.kind) {
        case TokenKind::Number: {
            advance();
            // `0.` и `1.` — число с пустой дробной частью; значимое значение
            // у него как у целого (ADR-0194).
            std::u16string text = token.text;
            if (!text.empty() && text.back() == u'.') {
                text.pop_back();
            }
            std::u16string error;
            if (!base::Decimal::parse(text, &error)) {
                fail(error, token);
            }
            auto node = std::make_unique<NumberLiteral>();
            node->text = text;
            node->span = token.span;
            return node;
        }
        case TokenKind::String: {
            advance();
            auto node = std::make_unique<StringLiteral>();
            node->value = token.literal;
            node->span = token.span;
            // Смежные строковые литералы платформа принимает как один текст:
            // `"GOST R 34.10-2001" "GOST R 34.11-2012"` встречается в корпусе
            // УТ 11.5.22, и `/CheckModules` такой модуль принимает.
            while (check(TokenKind::String)) {
                const Token& next = advance();
                node->value += next.literal;
                node->span.end = next.span.end;
            }
            return node;
        }
        case TokenKind::Date: {
            advance();
            auto node = std::make_unique<DateLiteral>();
            node->value = token.literal;
            node->span = token.span;
            return node;
        }
        case TokenKind::KwTrue:
        case TokenKind::KwFalse: {
            advance();
            auto node = std::make_unique<BoolLiteral>();
            node->value = token.kind == TokenKind::KwTrue;
            node->span = token.span;
            return node;
        }
        case TokenKind::KwUndefined: {
            advance();
            auto node = std::make_unique<UndefinedLiteral>();
            node->span = token.span;
            return node;
        }
        case TokenKind::KwNull: {
            advance();
            auto node = std::make_unique<NullLiteral>();
            node->span = token.span;
            return node;
        }
        case TokenKind::Identifier: {
            advance();
            auto node = std::make_unique<NameExpr>();
            node->name = token.text;
            node->span = token.span;
            return node;
        }
        // Контекстные ключевые слова не зарезервированы: в корпусе есть
        // переменные и реквизиты с такими именами — `Шаг = НаименованиеМетода
        // + "/…"`, `Знач = …`.  Структурные слова (`Если`, `Тогда`, `Цикл`,
        // `КонецПопытки`, …) остаются зарезервированными.
        case TokenKind::KwStep:
        case TokenKind::KwVal:
        case TokenKind::KwEach:
        case TokenKind::KwIn:
        case TokenKind::KwTo:
        case TokenKind::KwExport: {
            advance();
            auto node = std::make_unique<NameExpr>();
            node->name = token.text;
            node->span = token.span;
            return node;
        }
        case TokenKind::LParen: {
            advance();
            ExprPtr inner = parseExpression();
            (void)expect(TokenKind::RParen, u"Ожидалась закрывающая скобка");
            return inner;
        }
        case TokenKind::KwNew:
            return parseNew();
        case TokenKind::Question: {
            const base::SourcePosition begin = token.span.begin;
            advance(); // '?'
            (void)expect(TokenKind::LParen, u"Ожидалась открывающая скобка после '?'");
            auto node = std::make_unique<TernaryExpr>();
            node->condition = parseExpression();
            (void)expect(TokenKind::Comma, u"Ожидалась запятая в условном выражении");
            node->thenValue = parseExpression();
            (void)expect(TokenKind::Comma, u"Ожидалась запятая в условном выражении");
            node->elseValue = parseExpression();
            (void)expect(TokenKind::RParen, u"Ожидалась закрывающая скобка");
            return finish(std::move(node), begin);
        }
        default:
            fail(u"Ожидалось выражение", token);
        }
    }

    /// Список аргументов вызова.  Пустая позиция — пропущенный аргумент:
    /// `ПоказатьЗначение(, Получатель)` или хвостовая
    /// `СообщитьПользователю(Текст, , , );` в языке допустимы, платформа
    /// подставляет вместо них значения по умолчанию.  Позиций столько же,
    /// сколько запятых плюс одна; пропущенный аргумент — `nullptr` в списке.
    void parseCallArguments(std::vector<ExprPtr>& out) {
        if (check(TokenKind::RParen)) {
            return;
        }
        while (true) {
            if (check(TokenKind::RParen)) {
                // текущая позиция пустая, а запятая перед ней уже съедена
                out.push_back(nullptr);
                break;
            }
            if (check(TokenKind::Comma)) {
                out.push_back(nullptr);
                advance();
                continue;
            }
            out.push_back(parseExpression());
            if (!match(TokenKind::Comma)) {
                break;
            }
        }
    }

    ExprPtr parseNew() {
        const base::SourcePosition begin = current().span.begin;
        advance(); // Новый

        auto node = std::make_unique<NewExpr>();
        if (check(TokenKind::LParen)) {
            // Динамический конструктор: `Новый(Тип("Граница"), Параметры)`.
            // Первый аргумент — выражение типа, остальные — аргументы
            // конструктора.
            advance();
            std::vector<ExprPtr> arguments;
            parseCallArguments(arguments);
            (void)expect(TokenKind::RParen, u"Ожидалась закрывающая скобка");
            if (!arguments.empty()) {
                node->typeExpr = std::move(arguments.front());
            }
            for (std::size_t index = 1; index < arguments.size(); ++index) {
                node->arguments.push_back(std::move(arguments[index]));
            }
            return finish(std::move(node), begin);
        }
        node->typeName = expect(TokenKind::Identifier, u"Ожидалось имя типа").text;
        if (match(TokenKind::LParen)) {
            parseCallArguments(node->arguments);
            (void)expect(TokenKind::RParen, u"Ожидалась закрывающая скобка");
        }
        return finish(std::move(node), begin);
    }

    ExprPtr parsePostfix(ExprPtr expression) {
        while (true) {
            if (match(TokenKind::Dot)) {
                const Token& name =
                    expectName(u"Ожидалось имя свойства после '.'");
                auto node = std::make_unique<MemberExpr>();
                node->object = std::move(expression);
                node->member = name.text;
                node->span = base::SourceSpan{node->object->span.begin, name.span.end};
                expression = std::move(node);
                continue;
            }
            if (match(TokenKind::LBracket)) {
                auto node = std::make_unique<IndexExpr>();
                node->object = std::move(expression);
                node->index = parseExpression();
                (void)expect(TokenKind::RBracket, u"Ожидалась закрывающая квадратная скобка");
                node->span = base::SourceSpan{node->object->span.begin, previous().span.end};
                expression = std::move(node);
                continue;
            }
            if (match(TokenKind::LParen)) {
                auto node = std::make_unique<CallExpr>();
                node->callee = std::move(expression);
                parseCallArguments(node->arguments);
                (void)expect(TokenKind::RParen, u"Ожидалась закрывающая скобка");
                node->span = base::SourceSpan{node->callee->span.begin, previous().span.end};
                expression = std::move(node);
                continue;
            }
            break;
        }
        return expression;
    }

    std::vector<Token> tokens_;
    base::DiagnosticSink& diagnostics_;
    std::size_t index_ = 0;
};

} // namespace

std::unique_ptr<Module> parseModule(std::u16string_view source, base::DiagnosticSink& diagnostics) {
    std::vector<Token> tokens = tokenize(source, diagnostics);
    if (diagnostics.hasErrors()) {
        return nullptr;
    }
    try {
        return Parser(std::move(tokens), diagnostics).parse();
    } catch (const ParseError&) {
        return nullptr;
    }
}

} // namespace v8::bsl
