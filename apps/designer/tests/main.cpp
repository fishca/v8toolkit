#include <QCoreApplication>

#include <iostream>

#include "test_framework.h"

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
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
