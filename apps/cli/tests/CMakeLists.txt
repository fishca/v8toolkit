add_executable(v8_cli_tests
    main.cpp
    test_mxl_command.cpp
    test_ext_command.cpp)

# Тесты `ext` запускают собранный v8tool отдельным процессом: сборка тестов
# должна собирать и саму программу (путь к ней тест находит рядом с собой).
add_dependencies(v8_cli_tests v8tool)

target_include_directories(v8_cli_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/tests
    ${CMAKE_SOURCE_DIR}/apps/cli/src)

target_compile_definitions(v8_cli_tests PRIVATE
    V8_CLI_TEST_FIXTURES="${CMAKE_SOURCE_DIR}/tests/fixtures")

target_link_libraries(v8_cli_tests PRIVATE v8::cli_mxl v8::mxl)

add_test(NAME v8_cli_tests COMMAND v8_cli_tests)
