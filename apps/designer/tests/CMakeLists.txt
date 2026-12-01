add_executable(v8_designer_tests
    main.cpp
    test_form_document_json.cpp
    ../src/formdesign/form_document_json.cpp)

target_include_directories(v8_designer_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/tests
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(v8_designer_tests PRIVATE v8::formdesign Qt6::Core)

add_test(NAME v8_designer_tests COMMAND v8_designer_tests)
