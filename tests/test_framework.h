#pragma once

#include <iostream>
#include <string>
#include <vector>

namespace v8::test {

struct TestCase {
    const char* name;
    void (*function)();
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> tests;
    return tests;
}

inline int& failureCount() {
    static int failures = 0;
    return failures;
}

struct Registrar {
    Registrar(const char* name, void (*function)()) {
        registry().push_back(TestCase{name, function});
    }
};

inline void reportFailure(const char* file, int line, const char* expression) {
    ++failureCount();
    std::cerr << "  FAIL " << file << ":" << line << "  " << expression << '\n';
}

} // namespace v8::test

#define V8_TEST(name)                                                                              \
    static void name();                                                                            \
    static ::v8::test::Registrar v8_test_registrar_##name(#name, &name);                           \
    static void name()

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            ::v8::test::reportFailure(__FILE__, __LINE__, #condition);                             \
        }                                                                                          \
    } while (false)

#define CHECK_EQ(actual, expected) CHECK((actual) == (expected))
