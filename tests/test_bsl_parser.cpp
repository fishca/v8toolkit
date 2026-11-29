#include <string>

#include "test_framework.h"
#include "v8/base/diagnostic.h"
#include "v8/bsl/ast.h"
#include "v8/bsl/parser.h"

using v8::base::DiagnosticSink;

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

V8_TEST(parser_reports_unsupported_try) {
    DiagnosticSink diagnostics;
    const auto module = v8::bsl::parseModule(uR"(
Попытка
    Сообщить("x");
Исключение
КонецПопытки;
)",
                                             diagnostics);
    CHECK(module == nullptr);
    CHECK(diagnostics.hasErrors());
}
