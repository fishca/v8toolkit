#include "v8/bsl/interpreter.h"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

#include "v8/base/diagnostic.h"
#include "v8/base/string_utils.h"
#include "v8/bsl/parser.h"

namespace v8::bsl {
namespace {

constexpr int kMaxCallDepth = 256;
constexpr int kMaxIterations = 1'000'000;
constexpr int kMaxArraySize = 1'000'000;

struct RuntimeError {
    std::u16string message;
    base::SourceSpan span;
};

struct ReturnSignal {
    Value value;
};

struct BreakSignal {};
struct ContinueSignal {};

[[noreturn]] void runtimeError(const base::SourceSpan& span, std::u16string message) {
    throw RuntimeError{std::move(message), span};
}

std::u16string u16Number(std::int64_t value) {
    const std::string text = std::to_string(value);
    return std::u16string(text.begin(), text.end());
}

std::u16string formatRuntimeError(const RuntimeError& error) {
    std::u16string result = u"строка ";
    result += u16Number(error.span.begin.line);
    result += u", колонка ";
    result += u16Number(error.span.begin.column);
    result += u": ";
    result += error.message;
    return result;
}

class Environment {
public:
    explicit Environment(Environment* parent = nullptr) : parent_(parent) {}

    Value* find(const std::u16string& name) {
        for (Environment* env = this; env != nullptr; env = env->parent_) {
            if (Value* value = env->findLocal(name); value != nullptr) {
                return value;
            }
        }
        return nullptr;
    }

    Value* findLocal(const std::u16string& name) {
        const std::u16string key = base::foldCase(name);
        const auto it = variables_.find(key);
        return it == variables_.end() ? nullptr : &it->second;
    }

    void declare(const std::u16string& name, Value value) {
        variables_.insert_or_assign(base::foldCase(name), std::move(value));
    }

    void assign(const std::u16string& name, Value value) {
        if (Value* existing = find(name); existing != nullptr) {
            *existing = std::move(value);
            return;
        }
        declare(name, std::move(value));
    }

private:
    std::unordered_map<std::u16string, Value> variables_;
    Environment* parent_ = nullptr;
};

bool toBoolean(const Value& value, const base::SourceSpan& span) {
    if (value.type() != Value::Type::Boolean) {
        runtimeError(span, u"Ожидалось значение типа Булево, получено " + value.typeName());
    }
    return value.asBoolean();
}

base::Decimal requireNumber(const Value& value, const base::SourceSpan& span) {
    if (value.type() != Value::Type::Number) {
        runtimeError(span, u"Ожидалось значение типа Число, получено " + value.typeName());
    }
    return value.asNumber();
}

std::u16string requireString(const Value& value, const base::SourceSpan& span) {
    if (value.type() != Value::Type::String) {
        runtimeError(span, u"Ожидалось значение типа Строка, получено " + value.typeName());
    }
    return value.asString();
}

std::int64_t requireInteger(const Value& value, const base::SourceSpan& span) {
    const base::Decimal number = requireNumber(value, span);
    if (number != number.truncated()) {
        runtimeError(span, u"Ожидалось целое число, получено " + number.toString());
    }
    const double approximation = number.toDouble();
    if (approximation < static_cast<double>(std::numeric_limits<std::int64_t>::min()) ||
        approximation > static_cast<double>(std::numeric_limits<std::int64_t>::max())) {
        runtimeError(span, u"Число вне допустимого диапазона индекса");
    }
    return static_cast<std::int64_t>(approximation);
}

void requireArgCount(const std::u16string& name, std::size_t actual, std::size_t min,
                     std::size_t max, const base::SourceSpan& span) {
    if (actual >= min && actual <= max) {
        return;
    }
    std::u16string expected;
    if (min == max) {
        expected = u16Number(static_cast<std::int64_t>(min));
    } else {
        expected = u"от " + u16Number(static_cast<std::int64_t>(min)) + u" до " +
                   u16Number(static_cast<std::int64_t>(max));
    }
    runtimeError(span, u"Функция '" + name + u"' ожидает " + expected +
                           u" аргумент(ов), передано " +
                           u16Number(static_cast<std::int64_t>(actual)));
}

bool valuesEqual(const Value& lhs, const Value& rhs) {
    if (lhs.type() != rhs.type()) {
        return false;
    }
    switch (lhs.type()) {
    case Value::Type::Undefined:
    case Value::Type::Null:
        return true;
    case Value::Type::Boolean:
        return lhs.asBoolean() == rhs.asBoolean();
    case Value::Type::Number:
        return lhs.asNumber() == rhs.asNumber();
    case Value::Type::String:
        return base::equalsIgnoreCase(lhs.asString(), rhs.asString());
    case Value::Type::Date:
        return lhs.asDate() == rhs.asDate();
    case Value::Type::Array:
        return lhs.asArray() == rhs.asArray();
    case Value::Type::Structure:
        return lhs.asStructure() == rhs.asStructure();
    }
    return false;
}

int compareValues(const Value& lhs, const Value& rhs, const base::SourceSpan& span) {
    if (lhs.type() != rhs.type()) {
        runtimeError(span, u"Сравнение значений типов " + lhs.typeName() + u" и " + rhs.typeName() +
                               u" не поддерживается");
    }
    switch (lhs.type()) {
    case Value::Type::Number: {
        const std::strong_ordering ordering = lhs.asNumber() <=> rhs.asNumber();
        return ordering == std::strong_ordering::less
                   ? -1
                   : (ordering == std::strong_ordering::greater ? 1 : 0);
    }
    case Value::Type::String: {
        const std::u16string left = base::foldCase(lhs.asString());
        const std::u16string right = base::foldCase(rhs.asString());
        return left < right ? -1 : (right < left ? 1 : 0);
    }
    case Value::Type::Date: {
        const std::strong_ordering ordering = lhs.asDate() <=> rhs.asDate();
        return ordering == std::strong_ordering::less
                   ? -1
                   : (ordering == std::strong_ordering::greater ? 1 : 0);
    }
    default:
        runtimeError(span, u"Сравнение значений типа " + lhs.typeName() + u" не поддерживается");
    }
}

} // namespace

struct Interpreter::Impl {
    using Builtin = std::function<Value(const std::vector<Value>&, const base::SourceSpan&)>;

    std::unique_ptr<Environment> moduleEnvironment;
    std::unordered_map<std::u16string, const ProcDecl*> procedures;
    std::unordered_map<std::u16string, Builtin> builtins;
    OutputFn output;
    int callDepth = 0;
    /// Текст ошибки, которую обрабатывает ближайший блок `Исключение`; его
    /// возвращает `ОписаниеОшибки()` и повторяет `ВызватьИсключение;`.
    std::u16string currentError;
    /// Глубина вложенности обработчиков `Исключение`: без неё
    /// `ВызватьИсключение;` вне обработчика — ошибка.
    int handlerDepth = 0;

    Impl() {
        registerBuiltins();
    }

    RunResult run(const Module& module) {
        try {
            prepare(module);
            for (const StmtPtr& statement : module.statements) {
                if (dynamic_cast<const ProcDecl*>(statement.get()) != nullptr) {
                    continue;
                }
                executeStatement(*statement, *moduleEnvironment);
            }
            return RunResult{true, {}};
        } catch (const RuntimeError& error) {
            return RunResult{false, formatRuntimeError(error)};
        } catch (const ReturnSignal&) {
            return RunResult{false, u"Оператор Возврат вне процедуры или функции"};
        } catch (const BreakSignal&) {
            return RunResult{false, u"Оператор Прервать вне цикла"};
        } catch (const ContinueSignal&) {
            return RunResult{false, u"Оператор Продолжить вне цикла"};
        } catch (const std::exception& error) {
            return RunResult{false, base::fromUtf8(error.what())};
        }
    }

    void prepare(const Module& module) {
        moduleEnvironment = std::make_unique<Environment>(nullptr);
        procedures.clear();
        callDepth = 0;
        currentError.clear();
        handlerDepth = 0;
        for (const StmtPtr& statement : module.statements) {
            const auto* procedure = dynamic_cast<const ProcDecl*>(statement.get());
            if (procedure == nullptr) {
                continue;
            }
            const std::u16string key = base::foldCase(procedure->name);
            if (procedures.find(key) != procedures.end()) {
                runtimeError(procedure->span, u"Процедура или функция '" + procedure->name +
                                                  u"' уже определена в модуле");
            }
            procedures.emplace(key, procedure);
        }

        // 1C initializes module variables before any top-level code runs, so a
        // procedure called before its `Перем` line still sees Неопределено.
        for (const StmtPtr& statement : module.statements) {
            const auto* declaration = dynamic_cast<const VarDeclStmt*>(statement.get());
            if (declaration == nullptr) {
                continue;
            }
            for (const std::u16string& name : declaration->names) {
                if (moduleEnvironment->findLocal(name) == nullptr) {
                    moduleEnvironment->declare(name, Value::undefined());
                }
            }
        }
    }

    void executeBlock(const StmtList& block, Environment& environment) {
        for (const StmtPtr& statement : block) {
            if (dynamic_cast<const ProcDecl*>(statement.get()) != nullptr) {
                continue;
            }
            executeStatement(*statement, environment);
        }
    }

    void executeStatement(const Stmt& statement, Environment& environment) {
        if (const auto* assignment = dynamic_cast<const AssignStmt*>(&statement)) {
            Value value = evaluate(*assignment->value, environment);
            assign(*assignment->target, std::move(value), environment);
            return;
        }
        if (const auto* expression = dynamic_cast<const ExprStmt*>(&statement)) {
            (void)evaluate(*expression->expression, environment);
            return;
        }
        if (const auto* declaration = dynamic_cast<const VarDeclStmt*>(&statement)) {
            for (const std::u16string& name : declaration->names) {
                if (environment.findLocal(name) == nullptr) {
                    environment.declare(name, Value::undefined());
                }
            }
            return;
        }
        if (const auto* ifStatement = dynamic_cast<const IfStmt*>(&statement)) {
            for (const IfBranch& branch : ifStatement->branches) {
                if (toBoolean(evaluate(*branch.condition, environment), branch.condition->span)) {
                    executeBlock(branch.body, environment);
                    return;
                }
            }
            executeBlock(ifStatement->elseBody, environment);
            return;
        }
        if (const auto* whileStatement = dynamic_cast<const WhileStmt*>(&statement)) {
            int iterations = 0;
            while (toBoolean(evaluate(*whileStatement->condition, environment),
                             whileStatement->condition->span)) {
                if (++iterations > kMaxIterations) {
                    runtimeError(statement.span, u"Превышено максимальное число итераций");
                }
                try {
                    executeBlock(whileStatement->body, environment);
                } catch (const ContinueSignal&) {
                    continue;
                } catch (const BreakSignal&) {
                    break;
                }
            }
            return;
        }
        if (const auto* forStatement = dynamic_cast<const ForStmt*>(&statement)) {
            executeFor(*forStatement, environment);
            return;
        }
        if (const auto* forEach = dynamic_cast<const ForEachStmt*>(&statement)) {
            executeForEach(*forEach, environment);
            return;
        }
        if (const auto* tryStatement = dynamic_cast<const TryStmt*>(&statement)) {
            executeTry(*tryStatement, environment);
            return;
        }
        if (const auto* raiseStatement = dynamic_cast<const RaiseStmt*>(&statement)) {
            executeRaise(*raiseStatement, environment);
            return;
        }
        if (const auto* executeStatement = dynamic_cast<const ExecuteStmt*>(&statement)) {
            executeExecute(*executeStatement, environment);
            return;
        }
        if (const auto* returnStatement = dynamic_cast<const ReturnStmt*>(&statement)) {
            Value value = Value::undefined();
            if (returnStatement->value != nullptr) {
                value = evaluate(*returnStatement->value, environment);
            }
            throw ReturnSignal{std::move(value)};
        }
        if (dynamic_cast<const BreakStmt*>(&statement) != nullptr) {
            throw BreakSignal{};
        }
        if (dynamic_cast<const ContinueStmt*>(&statement) != nullptr) {
            throw ContinueSignal{};
        }
        runtimeError(statement.span, u"Неподдерживаемый вид оператора");
    }

    void executeFor(const ForStmt& statement, Environment& environment) {
        base::Decimal current =
            requireNumber(evaluate(*statement.from, environment), statement.from->span);
        const base::Decimal end =
            requireNumber(evaluate(*statement.to, environment), statement.to->span);
        const base::Decimal step =
            statement.step != nullptr
                ? requireNumber(evaluate(*statement.step, environment), statement.step->span)
                : base::Decimal::fromInteger(1);

        if (step.isZero()) {
            runtimeError(statement.span, u"Шаг цикла не может быть равен нулю");
        }

        int iterations = 0;
        while (step.sign() > 0 ? current <= end : current >= end) {
            if (++iterations > kMaxIterations) {
                runtimeError(statement.span, u"Превышено максимальное число итераций");
            }
            environment.assign(statement.variable, Value::number(current));
            try {
                executeBlock(statement.body, environment);
            } catch (const ContinueSignal&) {
                // fall through to the increment
            } catch (const BreakSignal&) {
                break;
            }
            current = current + step;
        }
    }

    void executeForEach(const ForEachStmt& statement, Environment& environment) {
        const Value collection = evaluate(*statement.collection, environment);
        std::vector<Value> items;
        if (collection.type() == Value::Type::Array) {
            items = collection.asArray()->items;
        } else if (collection.type() == Value::Type::Structure) {
            for (const auto& field : collection.asStructure()->fields) {
                items.push_back(field.second);
            }
        } else {
            runtimeError(statement.collection->span,
                         u"Перебор значений типа " + collection.typeName() + u" не поддерживается");
        }

        for (const Value& item : items) {
            environment.assign(statement.variable, item);
            try {
                executeBlock(statement.body, environment);
            } catch (const ContinueSignal&) {
                continue;
            } catch (const BreakSignal&) {
                break;
            }
        }
    }

    /// `Попытка … Исключение … КонецПопытки`: ошибки времени выполнения
    /// передаются обработчику, а `Прервать`/`Продолжить`/`Возврат`
    /// остаются управляющим переходом и проходят сквозь обработчик.
    void executeTry(const TryStmt& statement, Environment& environment) {
        try {
            executeBlock(statement.body, environment);
        } catch (const RuntimeError& error) {
            const std::u16string savedError = currentError;
            currentError = error.message;
            ++handlerDepth;
            try {
                executeBlock(statement.handler, environment);
            } catch (...) {
                --handlerDepth;
                currentError = savedError;
                throw;
            }
            --handlerDepth;
            currentError = savedError;
        }
    }

    /// `Выполнить <строка>;` — код из строки исполняется в текущей области
    /// видимости, как в платформе: переменные вызывающего контекста видны и
    /// изменяемы.
    void executeExecute(const ExecuteStmt& statement, Environment& environment) {
        const std::u16string text =
            requireString(evaluate(*statement.code, environment), statement.span);
        base::DiagnosticSink diagnostics;
        const std::unique_ptr<Module> module = parseModule(text, diagnostics);
        if (module == nullptr) {
            std::u16string message = u"Выполнить: код не разобран";
            for (const base::Diagnostic& diagnostic : diagnostics.diagnostics()) {
                message += u"\n";
                message += base::formatDiagnostic(diagnostic);
            }
            runtimeError(statement.span, std::move(message));
        }
        for (const StmtPtr& inner : module->statements) {
            if (dynamic_cast<const ProcDecl*>(inner.get()) != nullptr) {
                runtimeError(statement.span,
                             u"Выполнить: объявления процедур внутри кода не поддерживаются");
            }
            executeStatement(*inner, environment);
        }
    }

    void executeRaise(const RaiseStmt& statement, Environment& environment) {
        if (statement.value != nullptr) {
            const Value value = evaluate(*statement.value, environment);
            runtimeError(statement.span, value.toString());
        }
        if (handlerDepth == 0) {
            runtimeError(statement.span,
                         u"ВызватьИсключение без выражения можно использовать только "
                         u"в обработчике Исключение");
        }
        runtimeError(statement.span, currentError);
    }

    void assign(const Expr& target, Value value, Environment& environment) {
        if (const auto* name = dynamic_cast<const NameExpr*>(&target)) {
            environment.assign(name->name, std::move(value));
            return;
        }
        if (const auto* member = dynamic_cast<const MemberExpr*>(&target)) {
            Value object = evaluate(*member->object, environment);
            if (object.type() != Value::Type::Structure) {
                runtimeError(target.span, u"Присваивание свойству значения типа " +
                                              object.typeName() + u" не поддерживается");
            }
            object.asStructure()->set(member->member, std::move(value));
            return;
        }
        if (const auto* index = dynamic_cast<const IndexExpr*>(&target)) {
            Value object = evaluate(*index->object, environment);
            Value indexValue = evaluate(*index->index, environment);
            if (object.type() == Value::Type::Array) {
                const std::int64_t position = requireInteger(indexValue, index->index->span);
                const ArrayPtr array = object.asArray();
                if (position < 0 || position >= static_cast<std::int64_t>(array->items.size())) {
                    runtimeError(target.span,
                                 u"Индекс " + u16Number(position) + u" выходит за границы массива");
                }
                array->items[static_cast<std::size_t>(position)] = std::move(value);
                return;
            }
            if (object.type() == Value::Type::Structure) {
                const std::u16string key = requireString(indexValue, index->index->span);
                object.asStructure()->set(key, std::move(value));
                return;
            }
            runtimeError(target.span, u"Присваивание по индексу значению типа " +
                                          object.typeName() + u" не поддерживается");
        }
        runtimeError(target.span, u"Недопустимое выражение слева от знака '='");
    }

    Value evaluate(const Expr& expression, Environment& environment) {
        if (const auto* literal = dynamic_cast<const NumberLiteral*>(&expression)) {
            std::u16string error;
            const auto number = base::Decimal::parse(literal->text, &error);
            if (!number.has_value()) {
                runtimeError(expression.span, error);
            }
            return Value::number(*number);
        }
        if (const auto* literal = dynamic_cast<const StringLiteral*>(&expression)) {
            return Value::string(literal->value);
        }
        if (const auto* literal = dynamic_cast<const DateLiteral*>(&expression)) {
            const auto date = Date::parseLiteral(literal->value);
            if (!date.has_value()) {
                runtimeError(expression.span, u"Некорректная дата '" + literal->value + u"'");
            }
            return Value::date(*date);
        }
        if (const auto* literal = dynamic_cast<const BoolLiteral*>(&expression)) {
            return Value::boolean(literal->value);
        }
        if (dynamic_cast<const UndefinedLiteral*>(&expression) != nullptr) {
            return Value::undefined();
        }
        if (dynamic_cast<const NullLiteral*>(&expression) != nullptr) {
            return Value::null();
        }
        if (const auto* name = dynamic_cast<const NameExpr*>(&expression)) {
            Value* value = environment.find(name->name);
            if (value == nullptr) {
                runtimeError(expression.span, u"Переменная '" + name->name + u"' не определена");
            }
            return *value;
        }
        if (const auto* unary = dynamic_cast<const UnaryExpr*>(&expression)) {
            return evaluateUnary(*unary, environment);
        }
        if (const auto* binary = dynamic_cast<const BinaryExpr*>(&expression)) {
            return evaluateBinary(*binary, environment);
        }
        if (const auto* ternary = dynamic_cast<const TernaryExpr*>(&expression)) {
            const bool condition =
                toBoolean(evaluate(*ternary->condition, environment), ternary->condition->span);
            return condition ? evaluate(*ternary->thenValue, environment)
                             : evaluate(*ternary->elseValue, environment);
        }
        if (const auto* call = dynamic_cast<const CallExpr*>(&expression)) {
            return evaluateCall(*call, environment);
        }
        if (const auto* member = dynamic_cast<const MemberExpr*>(&expression)) {
            const Value object = evaluate(*member->object, environment);
            if (object.type() == Value::Type::Structure) {
                const Value* field = object.asStructure()->find(member->member);
                if (field == nullptr) {
                    runtimeError(expression.span, u"Свойство '" + member->member + u"' не найдено");
                }
                return *field;
            }
            runtimeError(expression.span, u"Обращение к свойству '" + member->member +
                                              u"' значения типа " + object.typeName() +
                                              u" не поддерживается");
        }
        if (const auto* index = dynamic_cast<const IndexExpr*>(&expression)) {
            const Value object = evaluate(*index->object, environment);
            const Value indexValue = evaluate(*index->index, environment);
            if (object.type() == Value::Type::Array) {
                const std::int64_t position = requireInteger(indexValue, index->index->span);
                const ArrayPtr array = object.asArray();
                if (position < 0 || position >= static_cast<std::int64_t>(array->items.size())) {
                    runtimeError(expression.span,
                                 u"Индекс " + u16Number(position) + u" выходит за границы массива");
                }
                return array->items[static_cast<std::size_t>(position)];
            }
            if (object.type() == Value::Type::Structure) {
                const std::u16string key = requireString(indexValue, index->index->span);
                const Value* field = object.asStructure()->find(key);
                if (field == nullptr) {
                    runtimeError(expression.span, u"Свойство '" + key + u"' не найдено");
                }
                return *field;
            }
            runtimeError(expression.span, u"Индексирование значения типа " + object.typeName() +
                                              u" не поддерживается");
        }
        if (const auto* construction = dynamic_cast<const NewExpr*>(&expression)) {
            return evaluateNew(*construction, environment);
        }
        runtimeError(expression.span, u"Неподдерживаемое выражение");
    }

    Value evaluateUnary(const UnaryExpr& expression, Environment& environment) {
        const Value operand = evaluate(*expression.operand, environment);
        switch (expression.op) {
        case UnaryOp::Plus:
            return Value::number(requireNumber(operand, expression.span));
        case UnaryOp::Minus:
            return Value::number(-requireNumber(operand, expression.span));
        case UnaryOp::Not:
            return Value::boolean(!toBoolean(operand, expression.span));
        }
        runtimeError(expression.span, u"Неподдерживаемая унарная операция");
    }

    Value evaluateBinary(const BinaryExpr& expression, Environment& environment) {
        if (expression.op == BinaryOp::And) {
            const bool left =
                toBoolean(evaluate(*expression.lhs, environment), expression.lhs->span);
            if (!left) {
                return Value::boolean(false);
            }
            return Value::boolean(
                toBoolean(evaluate(*expression.rhs, environment), expression.rhs->span));
        }
        if (expression.op == BinaryOp::Or) {
            const bool left =
                toBoolean(evaluate(*expression.lhs, environment), expression.lhs->span);
            if (left) {
                return Value::boolean(true);
            }
            return Value::boolean(
                toBoolean(evaluate(*expression.rhs, environment), expression.rhs->span));
        }

        const Value left = evaluate(*expression.lhs, environment);
        const Value right = evaluate(*expression.rhs, environment);

        try {
            switch (expression.op) {
            case BinaryOp::Add:
                if (left.type() == Value::Type::Number && right.type() == Value::Type::Number) {
                    return Value::number(left.asNumber() + right.asNumber());
                }
                if (left.type() == Value::Type::String || right.type() == Value::Type::String) {
                    return Value::string(left.toString() + right.toString());
                }
                runtimeError(expression.span, u"Операция '+' не поддерживается для типов " +
                                                  left.typeName() + u" и " + right.typeName());
            case BinaryOp::Sub:
                return Value::number(requireNumber(left, expression.span) -
                                     requireNumber(right, expression.span));
            case BinaryOp::Mul:
                return Value::number(requireNumber(left, expression.span) *
                                     requireNumber(right, expression.span));
            case BinaryOp::Div:
                return Value::number(requireNumber(left, expression.span) /
                                     requireNumber(right, expression.span));
            case BinaryOp::Mod: {
                const base::Decimal divisor = requireNumber(right, expression.span);
                const base::Decimal dividend = requireNumber(left, expression.span);
                // Остаток усечённого деления: a - b * целая_часть(a / b).
                // Для целых это обычный остаток; знак берётся от делимого,
                // как в платформе.
                return Value::number(dividend - divisor * (dividend / divisor).truncated());
            }
            case BinaryOp::Equal:
                return Value::boolean(valuesEqual(left, right));
            case BinaryOp::NotEqual:
                return Value::boolean(!valuesEqual(left, right));
            case BinaryOp::Less:
                return Value::boolean(compareValues(left, right, expression.span) < 0);
            case BinaryOp::LessEqual:
                return Value::boolean(compareValues(left, right, expression.span) <= 0);
            case BinaryOp::Greater:
                return Value::boolean(compareValues(left, right, expression.span) > 0);
            case BinaryOp::GreaterEqual:
                return Value::boolean(compareValues(left, right, expression.span) >= 0);
            case BinaryOp::And:
            case BinaryOp::Or:
                break;
            }
        } catch (const std::exception& error) {
            runtimeError(expression.span, base::fromUtf8(error.what()));
        }
        runtimeError(expression.span, u"Неподдерживаемая бинарная операция");
    }

    Value evaluateCall(const CallExpr& call, Environment& environment) {
        const auto* name = dynamic_cast<const NameExpr*>(call.callee.get());
        if (name == nullptr) {
            runtimeError(call.span, u"Вызов метода или выражения пока не поддерживается");
        }
        const std::u16string key = base::foldCase(name->name);
        const auto procedure = procedures.find(key);
        if (procedure != procedures.end()) {
            return callProcedure(*procedure->second, call.arguments, environment, call.span);
        }

        // Встроенные функции получают Неопределено на месте пропущенного
        // аргумента: значения по умолчанию платформенных методов проекту
        // неизвестны.
        std::vector<Value> arguments;
        arguments.reserve(call.arguments.size());
        for (const ExprPtr& argument : call.arguments) {
            arguments.push_back(argument != nullptr ? evaluate(*argument, environment)
                                                    : Value::undefined());
        }
        const auto builtin = builtins.find(key);
        if (builtin != builtins.end()) {
            return builtin->second(arguments, call.span);
        }
        runtimeError(call.span, u"Процедура или функция '" + name->name + u"' не найдена");
    }

    Value callProcedure(const ProcDecl& procedure, const std::vector<ExprPtr>& arguments,
                        Environment& caller, const base::SourceSpan& span) {
        if (arguments.size() > procedure.params.size()) {
            runtimeError(span, u"Слишком много аргументов при вызове '" + procedure.name +
                                   u"': ожидалось не более " +
                                   u16Number(static_cast<std::int64_t>(procedure.params.size())));
        }

        struct DepthGuard {
            int& depth;
            explicit DepthGuard(int& value) : depth(value) {
                ++depth;
            }
            ~DepthGuard() {
                --depth;
            }
        } guard(callDepth);

        if (callDepth > kMaxCallDepth) {
            runtimeError(span, u"Превышена максимальная глубина вызовов");
        }

        // Аргументы вычисляются в среде вызывающего, значения по умолчанию —
        // в среде вызываемой процедуры: параметр по умолчанию может ссылаться
        // на ранее объявленные параметры.
        std::vector<Value> values;
        values.reserve(procedure.params.size());
        for (std::size_t index = 0; index < arguments.size(); ++index) {
            values.push_back(arguments[index] != nullptr ? evaluate(*arguments[index], caller)
                                                         : Value::undefined());
        }

        Environment local(moduleEnvironment.get());
        for (std::size_t index = 0; index < procedure.params.size(); ++index) {
            const Param& parameter = procedure.params[index];
            const bool omitted = index >= values.size() || arguments[index] == nullptr;
            Value value = Value::undefined();
            if (!omitted) {
                value = values[index];
            } else if (parameter.defaultValue != nullptr) {
                value = evaluate(*parameter.defaultValue, local);
            } else if (index >= values.size()) {
                runtimeError(span, u"Не передан параметр '" + parameter.name + u"'");
            }
            local.declare(parameter.name, std::move(value));
        }

        try {
            executeBlock(procedure.body, local);
        } catch (const ReturnSignal& result) {
            return result.value;
        } catch (const BreakSignal&) {
            runtimeError(span, u"Оператор Прервать вне цикла");
        } catch (const ContinueSignal&) {
            runtimeError(span, u"Оператор Продолжить вне цикла");
        }
        return Value::undefined();
    }

    Value evaluateNew(const NewExpr& expression, Environment& environment) {
        if (expression.typeExpr != nullptr) {
            (void)evaluate(*expression.typeExpr, environment);
            runtimeError(expression.span,
                         u"Конструктор по значению типа пока не поддерживается");
        }
        const std::u16string type = base::foldCase(expression.typeName);
        // Пропущенный аргумент конструктора равносилен отсутствующему.
        const bool hasSizeArgument =
            !expression.arguments.empty() && expression.arguments[0] != nullptr;
        if (type == u"массив" || type == u"array") {
            auto array = std::make_shared<Array>();
            if (hasSizeArgument) {
                requireArgCount(u"Массив", expression.arguments.size(), 0, 1, expression.span);
                const Value sizeValue = evaluate(*expression.arguments[0], environment);
                const std::int64_t size = requireInteger(sizeValue, expression.span);
                if (size < 0 || size > kMaxArraySize) {
                    runtimeError(expression.span, u"Недопустимый размер массива");
                }
                array->items.resize(static_cast<std::size_t>(size), Value::undefined());
            }
            return Value::array(std::move(array));
        }
        if (type == u"структура" || type == u"structure") {
            if (hasSizeArgument) {
                runtimeError(expression.span,
                             u"Конструктор Структуры с параметрами пока не поддерживается");
            }
            return Value::structure(std::make_shared<Structure>());
        }
        runtimeError(expression.span, u"Тип '" + expression.typeName + u"' пока не поддерживается");
    }

    void registerBuiltins() {
        addBuiltin(u"Сообщить",
                   [this](const std::vector<Value>& args, const base::SourceSpan& span) {
                       requireArgCount(u"Сообщить", args.size(), 1, 1, span);
                       if (output) {
                           output(args[0].toString());
                       }
                       return Value::undefined();
                   });
        addBuiltin(u"Строка", [](const std::vector<Value>& args, const base::SourceSpan& span) {
            requireArgCount(u"Строка", args.size(), 1, 1, span);
            return Value::string(args[0].toString());
        });
        addBuiltin(u"ОписаниеОшибки",
                   [this](const std::vector<Value>& args, const base::SourceSpan& span) {
                       requireArgCount(u"ОписаниеОшибки", args.size(), 0, 0, span);
                       return Value::string(currentError);
                   });
        addBuiltin(u"Число", [](const std::vector<Value>& args, const base::SourceSpan& span) {
            requireArgCount(u"Число", args.size(), 1, 1, span);
            if (args[0].type() == Value::Type::Number) {
                return args[0];
            }
            const std::u16string text = base::trim(requireString(args[0], span));
            std::u16string error;
            const auto number = base::Decimal::parse(text, &error);
            if (!number.has_value()) {
                runtimeError(span, u"Не удалось преобразовать строку в число: " + error);
            }
            return Value::number(*number);
        });
        addBuiltin(u"СтрДлина", [](const std::vector<Value>& args, const base::SourceSpan& span) {
            requireArgCount(u"СтрДлина", args.size(), 1, 1, span);
            const std::u16string text = requireString(args[0], span);
            return Value::number(
                base::Decimal::fromInteger(static_cast<std::int64_t>(text.size())));
        });
        addBuiltin(u"Сред", [](const std::vector<Value>& args, const base::SourceSpan& span) {
            requireArgCount(u"Сред", args.size(), 3, 3, span);
            const std::u16string text = requireString(args[0], span);
            const std::int64_t start = requireInteger(args[1], span);
            const std::int64_t length = requireInteger(args[2], span);
            if (start < 1 || length < 0) {
                runtimeError(span, u"Недопустимые параметры функции Сред");
            }
            const std::size_t begin = static_cast<std::size_t>(start - 1);
            if (begin >= text.size()) {
                return Value::string(u"");
            }
            const std::size_t count =
                std::min(static_cast<std::size_t>(length), text.size() - begin);
            return Value::string(text.substr(begin, count));
        });
        addBuiltin(u"ВРег", [](const std::vector<Value>& args, const base::SourceSpan& span) {
            requireArgCount(u"ВРег", args.size(), 1, 1, span);
            return Value::string(base::toUpper(requireString(args[0], span)));
        });
        addBuiltin(u"НРег", [](const std::vector<Value>& args, const base::SourceSpan& span) {
            requireArgCount(u"НРег", args.size(), 1, 1, span);
            return Value::string(base::foldCase(requireString(args[0], span)));
        });
        addBuiltin(u"СокрЛП", [](const std::vector<Value>& args, const base::SourceSpan& span) {
            requireArgCount(u"СокрЛП", args.size(), 1, 1, span);
            return Value::string(base::trim(requireString(args[0], span)));
        });
        addBuiltin(u"Мин", [](const std::vector<Value>& args, const base::SourceSpan& span) {
            requireArgCount(u"Мин", args.size(), 1, 1000, span);
            base::Decimal result = requireNumber(args[0], span);
            for (std::size_t i = 1; i < args.size(); ++i) {
                const base::Decimal candidate = requireNumber(args[i], span);
                if (candidate < result) {
                    result = candidate;
                }
            }
            return Value::number(result);
        });
        addBuiltin(u"Макс", [](const std::vector<Value>& args, const base::SourceSpan& span) {
            requireArgCount(u"Макс", args.size(), 1, 1000, span);
            base::Decimal result = requireNumber(args[0], span);
            for (std::size_t i = 1; i < args.size(); ++i) {
                const base::Decimal candidate = requireNumber(args[i], span);
                if (candidate > result) {
                    result = candidate;
                }
            }
            return Value::number(result);
        });
        addBuiltin(u"Цел", [](const std::vector<Value>& args, const base::SourceSpan& span) {
            requireArgCount(u"Цел", args.size(), 1, 1, span);
            return Value::number(requireNumber(args[0], span).truncated());
        });
        addBuiltin(u"Окр", [](const std::vector<Value>& args, const base::SourceSpan& span) {
            requireArgCount(u"Окр", args.size(), 2, 3, span);
            const base::Decimal number = requireNumber(args[0], span);
            const std::int64_t digits = requireInteger(args[1], span);
            if (digits < -18 || digits > 18) {
                runtimeError(span, u"Разрядность округления вне диапазона");
            }
            return Value::number(number.rounded(static_cast<int>(digits)));
        });
    }

    void addBuiltin(std::u16string name, Builtin function) {
        builtins.insert_or_assign(base::foldCase(name), std::move(function));
    }
};

Interpreter::Interpreter() : impl_(std::make_unique<Impl>()) {}

Interpreter::~Interpreter() = default;

void Interpreter::setOutput(OutputFn output) {
    impl_->output = std::move(output);
}

RunResult Interpreter::run(const Module& module) {
    return impl_->run(module);
}

} // namespace v8::bsl
