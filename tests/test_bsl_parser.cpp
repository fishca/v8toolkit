#include <string>

#include "test_framework.h"
#include "v8/base/diagnostic.h"
#include "v8/bsl/ast.h"
#include "v8/bsl/parser.h"

using v8::base::DiagnosticSink;

V8_TEST(parser_allows_omitted_arguments) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
ПоказатьЗначение(, Получатель);
Метод(Значение, , Истина);
Метод(Значение, );
Метод(,,,);
)",
                                             diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(module != nullptr);
    CHECK_EQ(module->statements.size(), static_cast<std::size_t>(4));
    const auto* second = dynamic_cast<const v8::bsl::ExprStmt*>(module->statements[1].get());
    CHECK(second != nullptr);
    const auto* call = dynamic_cast<const v8::bsl::CallExpr*>(second->expression.get());
    CHECK(call != nullptr);
    CHECK_EQ(call->arguments.size(), static_cast<std::size_t>(3));
    CHECK(call->arguments[1] == nullptr);
    const auto* fourth = dynamic_cast<const v8::bsl::ExprStmt*>(module->statements[3].get());
    CHECK(fourth != nullptr);
    const auto* empty = dynamic_cast<const v8::bsl::CallExpr*>(fourth->expression.get());
    CHECK(empty != nullptr);
    CHECK_EQ(empty->arguments.size(), static_cast<std::size_t>(4));
}

V8_TEST(parser_allows_keyword_property_names) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
Обработчик.Процедура = "Модуль.Метод";
Код = КодВозвратаДиалога.Прервать;
Строка.Шаг = 0;
Параметры.Значение = 1;
)",
                                             diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(module != nullptr);
    CHECK_EQ(module->statements.size(), static_cast<std::size_t>(4));
}

V8_TEST(parser_builds_async_procedure_and_await) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
Асинх Процедура Загрузить(Знач Адрес)
    Результат = Ждать Скачать(Адрес);
    Сообщить(Результат);
КонецПроцедуры
)",
                                             diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(module != nullptr);
    CHECK_EQ(module->statements.size(), static_cast<std::size_t>(1));
}

V8_TEST(parser_builds_raise_with_arguments) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
Попытка
    ВызватьИсключение("текст", КатегорияОшибки.ОшибкаКонфигурации);
Исключение
КонецПопытки;
)",
                                             diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(module != nullptr);
}

V8_TEST(parser_builds_new_with_dynamic_type) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
Ключ = Новый(Тип("РегистрСведенийКлючЗаписи.Курсы"), Параметры);
Массив = Новый Массив(, );
Структура = Новый Структура("", );
)",
                                             diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(module != nullptr);
    CHECK_EQ(module->statements.size(), static_cast<std::size_t>(3));
}

V8_TEST(parser_accepts_measured_date_literal_forms) {
    for (const std::u16string& source :
         {std::u16string(uR"(Дата1 = '00010101';)"),
          std::u16string(uR"(Дата2 = '000101010000';)"),
          std::u16string(uR"(Дата3 = '00010101000000';)"),
          std::u16string(uR"(Дата4 = '0001-01-01';)"),
          std::u16string(uR"(Дата5 = '0001,01,01';)"),
          std::u16string(uR"(Дата6 = '2023-12-31T23:59:59';)")}) {
        DiagnosticSink diagnostics;
        const auto module = v8::bsl::parseModule(source, diagnostics);
        CHECK(module != nullptr);
        CHECK(!diagnostics.hasErrors());
    }
}

V8_TEST(parser_rejects_broken_date_literal) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(Дата = '000101';)", diagnostics);
    CHECK(module == nullptr);
    CHECK(diagnostics.hasErrors());
}

V8_TEST(parser_accepts_number_with_trailing_dot) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
Значение = 0.;
Если Приход[Вид] < 0. Тогда
    Сообщить("минус");
КонецЕсли;
)",
                                             diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(module != nullptr);
    CHECK_EQ(module->statements.size(), static_cast<std::size_t>(2));
}

V8_TEST(parser_accepts_multiline_literal_with_comment_lines) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
ТекстЗапроса = "ВЫБРАТЬ
|	Т.Ссылка КАК Ссылка
// Комментарий с "кавычкой" внутри строки запроса
|ИЗ
|	Справочник.Организации КАК Т";
)",
                                             diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(module != nullptr);
    CHECK_EQ(module->statements.size(), static_cast<std::size_t>(1));
}

V8_TEST(parser_allows_contextual_keyword_as_variable) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
Шаг = 1;
Значение = Шаг + 2;
)",
                                             diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(module != nullptr);
    CHECK_EQ(module->statements.size(), static_cast<std::size_t>(2));
}

V8_TEST(parser_concatenates_adjacent_string_literals) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
Имя = "GOST R 34.10-2001" "GOST R 34.11-2012";
Текст = ""
    ""
    + Имя;
)",
                                             diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(module != nullptr);
    CHECK_EQ(module->statements.size(), static_cast<std::size_t>(2));
    const auto* first = dynamic_cast<const v8::bsl::AssignStmt*>(module->statements[0].get());
    CHECK(first != nullptr);
    const auto* literal = dynamic_cast<const v8::bsl::StringLiteral*>(first->value.get());
    CHECK(literal != nullptr);
    CHECK_EQ(literal->value, u"GOST R 34.10-2001GOST R 34.11-2012");
}

V8_TEST(parser_builds_execute_statement) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"BSL(
Выполнить ИмяМетода + "(" + Параметры + ")";
)BSL",
                                             diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(module != nullptr);
    CHECK_EQ(module->statements.size(), static_cast<std::size_t>(1));
    CHECK(dynamic_cast<const v8::bsl::ExecuteStmt*>(module->statements[0].get()) != nullptr);
}

V8_TEST(parser_allows_contextual_name_in_parameters_and_loops) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
Процедура ПерейтиКШагуМастера(Знач Шаг)
    Для Шаг = 1 По Отступ Цикл
        Сообщить(Шаг);
    КонецЦикла;
    Для Каждого Шаг Из Структура Цикл
        Сообщить(Шаг);
    КонецЦикла;
КонецПроцедуры
)",
                                             diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(module != nullptr);
    const auto* procedure = dynamic_cast<const v8::bsl::ProcDecl*>(module->statements[0].get());
    CHECK(procedure != nullptr);
    CHECK_EQ(procedure->params.size(), static_cast<std::size_t>(1));
    CHECK_EQ(procedure->params[0].name, u"Шаг");
}

V8_TEST(parser_accepts_dotted_date_literal) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(Дата = '0001.01.01';)", diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(module != nullptr);
}

V8_TEST(parser_builds_module) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
Перем МодульнаяПеременная;

Функция Сумма(А, Б = 0)
    Возврат А + Б;
КонецФункции

Сообщить(Сумма(2, 3));
)",
                                             diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(module != nullptr);
    CHECK_EQ(module->statements.size(), static_cast<std::size_t>(3));
}

V8_TEST(parser_reports_missing_end_keyword) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
Если Истина Тогда
    Сообщить("нет конца");
)",
                                             diagnostics);
    CHECK(module == nullptr);
    CHECK(diagnostics.hasErrors());
}

V8_TEST(parser_builds_ternary_expression) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
Значение = ?(1 > 2, "больше", "меньше");
)",
                                             diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(module != nullptr);
    CHECK_EQ(module->statements.size(), static_cast<std::size_t>(1));
}

V8_TEST(parser_requires_three_operands_in_ternary) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
Значение = ?(1 > 2, "больше");
)",
                                             diagnostics);
    CHECK(module == nullptr);
    CHECK(diagnostics.hasErrors());
}

V8_TEST(parser_builds_try_except) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
Попытка
    ВызватьИсключение "сбой";
Исключение
    Сообщить(ОписаниеОшибки());
КонецПопытки;
)",
                                             diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(module != nullptr);
    CHECK_EQ(module->statements.size(), static_cast<std::size_t>(1));
}

V8_TEST(parser_builds_try_without_handler) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
Попытка
    Сообщить("x");
КонецПопытки;
)",
                                             diagnostics);
    CHECK(!diagnostics.hasErrors());
    CHECK(module != nullptr);
}

V8_TEST(parser_reports_missing_end_try) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
Попытка
    Сообщить("x");
)",
                                             diagnostics);
    CHECK(module == nullptr);
    CHECK(diagnostics.hasErrors());
}
