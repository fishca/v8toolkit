#pragma once

#include <memory>
#include <string>
#include <vector>

#include "v8/base/diagnostic.h"

namespace v8::bsl {

struct Node {
    base::SourceSpan span;
    virtual ~Node() = default;
};

struct Expr : Node {};
using ExprPtr = std::unique_ptr<Expr>;

struct Stmt : Node {};
using StmtPtr = std::unique_ptr<Stmt>;
using StmtList = std::vector<StmtPtr>;

enum class UnaryOp { Plus, Minus, Not };

enum class BinaryOp {
    Add,
    Sub,
    Mul,
    Div,
    /// `%` — остаток от деления (знак — как у делимого).
    Mod,
    Equal,
    NotEqual,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
    And,
    Or,
};

struct NumberLiteral : Expr {
    std::u16string text;
};

struct StringLiteral : Expr {
    std::u16string value;
};

struct DateLiteral : Expr {
    std::u16string value;
};

struct BoolLiteral : Expr {
    bool value = false;
};

struct UndefinedLiteral : Expr {};
struct NullLiteral : Expr {};

struct NameExpr : Expr {
    std::u16string name;
};

struct UnaryExpr : Expr {
    UnaryOp op = UnaryOp::Plus;
    ExprPtr operand;
};

struct BinaryExpr : Expr {
    BinaryOp op = BinaryOp::Add;
    ExprPtr lhs;
    ExprPtr rhs;
};

struct CallExpr : Expr {
    ExprPtr callee;
    /// Пропущенный аргумент (`Метод(a, , b)`) — элемент `nullptr`.
    std::vector<ExprPtr> arguments;
};

struct MemberExpr : Expr {
    ExprPtr object;
    std::u16string member;
};

struct IndexExpr : Expr {
    ExprPtr object;
    ExprPtr index;
};

struct NewExpr : Expr {
    std::u16string typeName;
    /// Динамический тип (`Новый(Тип("Граница"), Параметры)`); тогда
    /// `typeName` пуст.
    ExprPtr typeExpr;
    /// Пропущенный аргумент конструктора — элемент `nullptr`.
    std::vector<ExprPtr> arguments;
};

/// Условное выражение `?(Условие, Истина, Ложь)` — единственный трёхместный
/// оператор BSL.  Ветви вычисляются лениво: берётся только выбранная.
struct TernaryExpr : Expr {
    ExprPtr condition;
    ExprPtr thenValue;
    ExprPtr elseValue;
};

struct ExprStmt : Stmt {
    ExprPtr expression;
};

struct AssignStmt : Stmt {
    ExprPtr target;
    ExprPtr value;
};

struct VarDeclStmt : Stmt {
    std::vector<std::u16string> names;
};

struct IfBranch {
    ExprPtr condition;
    StmtList body;
    base::SourceSpan span;
};

struct IfStmt : Stmt {
    std::vector<IfBranch> branches;
    StmtList elseBody;
};

struct WhileStmt : Stmt {
    ExprPtr condition;
    StmtList body;
};

struct ForStmt : Stmt {
    std::u16string variable;
    ExprPtr from;
    ExprPtr to;
    ExprPtr step; // may be null, default is 1
    StmtList body;
};

struct ForEachStmt : Stmt {
    std::u16string variable;
    ExprPtr collection;
    StmtList body;
};

struct ReturnStmt : Stmt {
    ExprPtr value; // may be null for procedures
};

/// `ВызватьИсключение [Выражение];`.  Без выражения повторяет исключение,
/// которое сейчас обрабатывается, и вне обработчика `Исключение` запрещён.
struct RaiseStmt : Stmt {
    ExprPtr value; // may be null
};

/// `Выполнить <строка>;` — исполнение кода, заданного выражением-строкой.
struct ExecuteStmt : Stmt {
    ExprPtr code;
};

/// `Попытка … Исключение … КонецПопытки`.  Блок `Исключение` необязателен:
/// `Попытка … КонецПопытки` глушит ошибки.
struct TryStmt : Stmt {
    StmtList body;
    StmtList handler;
    /// Позиция ключевого слова `Исключение` — для диагностики.
    base::SourceSpan handlerSpan;
};

struct BreakStmt : Stmt {};
struct ContinueStmt : Stmt {};

struct Param {
    std::u16string name;
    ExprPtr defaultValue; // may be null
};

struct ProcDecl : Stmt {
    bool isFunction = false;
    std::u16string name;
    std::vector<Param> params;
    StmtList body;
};

struct Module {
    StmtList statements;
};

} // namespace v8::bsl
