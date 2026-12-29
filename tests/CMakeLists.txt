add_executable(v8_tests
    main.cpp
    test_base.cpp
    test_xml.cpp
    test_bsl_lexer.cpp
    test_bsl_parser.cpp
    test_interpreter.cpp
    test_metadata.cpp
    test_metadata_cf.cpp
    test_metadata_edt.cpp
    test_metadata_config_writer.cpp
    test_external_object.cpp
    test_external_form_edit.cpp
    test_form.cpp
    test_formdesign.cpp
    test_mxl.cpp
    test_mxl_edit.cpp
    test_mxl_writer.cpp
    test_storage_inflate.cpp
    test_storage_zip.cpp
    test_storage_pages.cpp
    test_storage_container.cpp
    test_storage_1cd.cpp
    test_storage_1cd_free_pages.cpp
    test_storage_database_create.cpp
    test_storage_index_keys.cpp
    test_storage_1cd_write.cpp)

target_include_directories(v8_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# Фикстуры EDT — это деревья каталогов, поэтому их не собирают в рантайме.
target_compile_definitions(v8_tests PRIVATE
    V8_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

target_link_libraries(v8_tests PRIVATE v8::bsl v8::metadata v8::storage v8::form
    v8::formdesign v8::mxl v8::xml)

add_test(NAME v8_tests COMMAND v8_tests)
