#include <string>
#include <vector>

#include "test_framework.h"
#include "v8/base/diagnostic.h"
#include "v8/bsl/interpreter.h"
#include "v8/bsl/parser.h"

namespace {

struct RunOutput {
    bool success = false;
    std::u16string error;
    std::vector<std::u16string> messages;
};

RunOutput runSource(const std::u16string& source) {
    v8::base::DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(source, diagnostics);
    if (module == nullptr) {
        RunOutput output;
        output.success = false;
        for (const auto& diagnostic : diagnostics.diagnostics()) {
            output.error += v8::base::formatDiagnostic(diagnostic);
            output.error += u"\n";
        }
        return output;
    }

    RunOutput output;
    v8::bsl::Interpreter interpreter;
    interpreter.setOutput(
        [&output](const std::u16string& message) { output.messages.push_back(message); });
    const v8::bsl::RunResult result = interpreter.run(*module);
    output.success = result.success;
    output.error = result.error;
    return output;
}

} // namespace

V8_TEST(interpreter_procedure_and_strings) {
    const RunOutput output = runSource(uR"(
Процедура Привет(Имя)
    Сообщить("Привет, " + Имя + "!");
КонецПроцедуры

Привет("мир");
)");
    CHECK(output.success);
    CHECK_EQ(output.messages.size(), static_cast<std::size_t>(1));
    CHECK_EQ(output.messages[0], u"Привет, мир!");
}

V8_TEST(interpreter_arithmetic_loop_and_if) {
    const RunOutput output = runSource(uR"(
Сумма = 0;
Для Счётчик = 1 По 5 Цикл
    Сумма = Сумма + Счётчик;
КонецЦикла;
Сообщить(Сумма);

Если Сумма = 15 Тогда
    Сообщить("верно");
Иначе
    Сообщить("неверно");
КонецЕсли;
)");
    CHECK(output.success);
    CHECK_EQ(output.messages.size(), static_cast<std::size_t>(2));
    CHECK_EQ(output.messages[0], u"15");
    CHECK_EQ(output.messages[1], u"верно");
}

V8_TEST(interpreter_function_and_recursion) {
    const RunOutput output = runSource(uR"(
Функция Факториал(Н)
    Если Н <= 1 Тогда
        Возврат 1;
    КонецЕсли;
    Возврат Н * Факториал(Н - 1);
КонецФункции

Сообщить(Факториал(5));
)");
    CHECK(output.success);
    CHECK_EQ(output.messages.at(0), u"120");
}

V8_TEST(interpreter_string_builtins) {
    const RunOutput output = runSource(uR"(
Сообщить(СтрДлина("Привет"));
Сообщить(Сред("Привет", 2, 3));
Сообщить(ВРег("abc"));
Сообщить(СокрЛП("  текст  "));
)");
    CHECK(output.success);
    CHECK_EQ(output.messages.at(0), u"6");
    CHECK_EQ(output.messages.at(1), u"рив");
    CHECK_EQ(output.messages.at(2), u"ABC");
    CHECK_EQ(output.messages.at(3), u"текст");
}

V8_TEST(interpreter_arrays_and_structures) {
    const RunOutput output = runSource(uR"(
Массив = Новый Массив(2);
Массив[0] = 10;
Массив[1] = 20;
Сообщить(Массив[0] + Массив[1]);

Структура = Новый Структура;
Структура.Имя = "Тест";
Сообщить(Структура.Имя);
)");
    CHECK(output.success);
    CHECK_EQ(output.messages.at(0), u"30");
    CHECK_EQ(output.messages.at(1), u"Тест");
}

V8_TEST(interpreter_while_break_continue) {
    const RunOutput output = runSource(uR"(
Счётчик = 0;
Пока Счётчик < 10 Цикл
    Счётчик = Счётчик + 1;
    Если Счётчик = 3 Тогда
        Продолжить;
    КонецЕсли;
    Если Счётчик = 5 Тогда
        Прервать;
    КонецЕсли;
КонецЦикла;
Сообщить(Счётчик);
)");
    CHECK(output.success);
    CHECK_EQ(output.messages.at(0), u"5");
}

V8_TEST(interpreter_identifiers_are_case_insensitive) {
    const RunOutput output = runSource(uR"(
СУММА = 1;
сумма = сумма + 1;
Сообщить(Сумма);
)");
    CHECK(output.success);
    CHECK_EQ(output.messages.at(0), u"2");
}

V8_TEST(interpreter_reports_division_by_zero) {
    const RunOutput output = runSource(uR"(
Сообщить(1 / 0);
)");
    CHECK(!output.success);
    CHECK(output.error.find(u"Деление на ноль") != std::u16string::npos);
}

V8_TEST(interpreter_reports_undefined_variable) {
    const RunOutput output = runSource(uR"(
Сообщить(НеизвестнаяПеременная);
)");
    CHECK(!output.success);
    CHECK(output.error.find(u"не определена") != std::u16string::npos);
}

V8_TEST(interpreter_module_variables_are_visible_before_declaration) {
    const RunOutput output = runSource(uR"(
Процедура Показать()
    Сообщить(Модульная);
КонецПроцедуры

Показать();
Перем Модульная;
)");
    CHECK(output.success);
    CHECK_EQ(output.messages.at(0), u"Неопределено");
}

V8_TEST(interpreter_break_does_not_escape_procedure) {
    const RunOutput output = runSource(uR"(
Процедура Ломать()
    Прервать;
КонецПроцедуры

Для Счётчик = 1 По 3 Цикл
    Ломать();
    Сообщить("итерация");
КонецЦикла;
)");
    CHECK(!output.success);
    CHECK(output.error.find(u"Прервать вне цикла") != std::u16string::npos);
}
