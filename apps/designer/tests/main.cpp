#include <QApplication>
#include <QByteArray>

#include <iostream>

#include "formui/form_style.h"
#include "test_framework.h"

int main(int argc, char** argv) {
    // Тесты BslEditor создают виджеты; на CI дисплея нет, поэтому Qt должен
    // использовать offscreen-платформу.
    qputenv("QT_QPA_PLATFORM", QByteArray("offscreen"));
    QApplication application(argc, argv);
    // Под offscreen-платформой Qt не читает каталог шрифтов Windows, и тесты
    // проверяли бы раскладку в Inter вместо Segoe UI (ADR-0162).
    v8::formui::style::ensureFormFonts();
    int failedTests = 0;
    for (const v8::test::TestCase& testCase : v8::test::registry()) {
        const int before = v8::test::failureCount();
        std::cout << "[ RUN  ] " << testCase.name << '\n';
        testCase.function();
        if (v8::test::failureCount() == before) {
            std::cout << "[  OK  ] " << testCase.name << '\n';
        } else {
            std::cout << "[ FAIL ] " << testCase.name << '\n';
            ++failedTests;
        }
    }

    const int total = static_cast<int>(v8::test::registry().size());
    std::cout << "\n"
              << (total - failedTests) << "/" << total << " тестов пройдено, "
              << v8::test::failureCount() << " проверок провалено\n";
    return failedTests == 0 ? 0 : 1;
}
