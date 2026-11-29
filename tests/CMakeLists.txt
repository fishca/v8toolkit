add_executable(v8_tests
    main.cpp
    test_base.cpp
    test_bsl_lexer.cpp
    test_bsl_parser.cpp
    test_interpreter.cpp
    test_metadata.cpp)

target_include_directories(v8_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

target_link_libraries(v8_tests PRIVATE v8::bsl v8::metadata)

add_test(NAME v8_tests COMMAND v8_tests)
