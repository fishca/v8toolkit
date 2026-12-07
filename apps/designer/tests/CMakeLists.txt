add_executable(v8_designer_tests
    main.cpp
    test_catalog_create.cpp
    test_database_create.cpp
    test_form_document_json.cpp
    test_bsl_folding.cpp
    test_bsl_editor.cpp
    ../src/bsl_editor.cpp
    ../src/bsl_folding.cpp
    ../src/bsl_highlighter.cpp
    ../src/formui/form_theme.cpp
    ../src/catalog_create.cpp
    ../src/scheduled_job_dialog.cpp
    ../src/scheduled_job_dialog.h
    ../src/object_dialog.cpp
    ../src/object_dialog.h
    ../src/accumulation_register_dialog.cpp
    ../src/accumulation_register_dialog.h
    ../src/shell/theme.cpp
    ../src/shell/chrome.cpp
    ../src/formdesign/form_document_json.cpp
    test_scheduled_job_dialog.cpp
    test_object_dialog.cpp
    test_form_layout.cpp
    ../src/formui/form_layout.cpp)

target_include_directories(v8_designer_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/tests
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(v8_designer_tests PRIVATE v8::formdesign v8::metadata Qt6::Widgets)
if(WIN32)
    target_link_libraries(v8_designer_tests PRIVATE dwmapi)
endif()

add_test(NAME v8_designer_tests COMMAND v8_designer_tests)
